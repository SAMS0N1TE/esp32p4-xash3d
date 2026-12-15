// SPDX-License-Identifier: GPL-3.0-or-later
// T-Display-P4 AMOLED. RM69A10 and GT9895 sequences adapted from
// LakeShark's ls_panel.c and ls_touch.c and LilyGO's cpp_bus_driver.
#include "tdisplay.h"
#include "display.h"
#include "driver/i2c_master.h"
#include "esp_cache.h"
#include "esp_check.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ls_font.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include <string.h>
#include <math.h>

static const char *TAG = "tdp4";
static i2c_master_bus_handle_t bus;
static i2c_master_dev_handle_t xl, gt;
static esp_lcd_panel_io_handle_t dbi;
static uint32_t report;
#define CHECK(x) ESP_RETURN_ON_ERROR((x), TAG, "%s", #x)

static esp_err_t device(uint8_t addr, i2c_master_dev_handle_t *dev)
{
    i2c_device_config_t d = {.device_address = addr, .scl_speed_hz = addr == 0x5d ? 100000 : 400000,
                             .dev_addr_length = I2C_ADDR_BIT_LEN_7};
    return i2c_master_bus_add_device(bus, &d, dev);
}

// Change only the requested XL9535 pin. Set its latch before its direction.
static esp_err_t pin(int n, bool high)
{
    uint8_t bit = 1u << (n & 7);
    for (int r = 2; r <= 6; r += 4) {
        uint8_t bytes[2] = {r + n / 8, 0};
        CHECK(i2c_master_transmit_receive(xl, bytes, 1, bytes + 1, 1, 50));
        bytes[1] = (bytes[1] & ~bit) | ((r == 2 && high) ? bit : 0);
        CHECK(i2c_master_transmit(xl, bytes, 2, 50));
    }
    return ESP_OK;
}

esp_err_t td_power(void)
{
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = GPIO_NUM_7, .scl_io_num = GPIO_NUM_8,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    CHECK(i2c_new_master_bus(&cfg, &bus));
    CHECK(device(0x20, &xl));
    CHECK(pin(2, false));
    CHECK(pin(3, false));
    CHECK(pin(0, false));
    // The expander stays powered during a warm restart from LakeShark.
    // Reset the card before the SD host negotiates a new bus width.
    CHECK(pin(13, true));
    vTaskDelay(pdMS_TO_TICKS(250));
    CHECK(pin(13, false)); // IO15 on bank 1, active low SD power.
#ifdef LAKESHARK_XASH_HAS_AUDIO
    CHECK(pin(6, true));
#endif
    CHECK(pin(3, true));
    vTaskDelay(pdMS_TO_TICKS(120));
    return ESP_OK;
}

esp_err_t td_panel(esp_lcd_panel_handle_t *p)
{
    static esp_ldo_channel_handle_t phy;
    const esp_ldo_channel_config_t power = {.chan_id = 3, .voltage_mv = 2500};
    CHECK(esp_ldo_acquire_channel(&power, &phy));
    // LDO 4 is already held by the SD driver at 3.3 V.
    CHECK(pin(2, false));
    vTaskDelay(pdMS_TO_TICKS(10));
    CHECK(pin(2, true));
    vTaskDelay(pdMS_TO_TICKS(120));
    esp_lcd_dsi_bus_handle_t dsi;
    esp_lcd_dsi_bus_config_t bc = {.bus_id = 0, .num_data_lanes = 2,
        .phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT, .lane_bit_rate_mbps = 1000};
    CHECK(esp_lcd_new_dsi_bus(&bc, &dsi));
    esp_lcd_dbi_io_config_t io = {.lcd_cmd_bits = 8, .lcd_param_bits = 8};
    CHECK(esp_lcd_new_panel_io_dbi(dsi, &io, &dbi));
    static const uint8_t init[][6] = {
        {0xfe,1,0xfd},{0x80,1,0xfc},{0xfe,1,0},
        {0x2a,4,0,0,2,0x37},{0x2b,4,0,0,4,0xcf},
        {0x31,4,0,3,2,0x34},{0x30,4,0,0,4,0xcf},
        {0x12,1,0},{0x35,1,0},{0x51,1,0}
    };
    for (int i=0; i < sizeof(init)/sizeof(init[0]); ++i)
        CHECK(esp_lcd_panel_io_tx_param(dbi, init[i][0], init[i]+2, init[i][1]));
    CHECK(esp_lcd_panel_io_tx_param(dbi, 0x11, NULL, 0));
    vTaskDelay(pdMS_TO_TICKS(120));
    CHECK(esp_lcd_panel_io_tx_param(dbi, 0x29, NULL, 0));
    const esp_lcd_dpi_panel_config_t dpi = {
        .dpi_clk_src = MIPI_DSI_DPI_CLK_SRC_DEFAULT, .dpi_clock_freq_mhz = 48,
        .in_color_format = LCD_COLOR_FMT_RGB565, .out_color_format = LCD_COLOR_FMT_RGB565,
        .num_fbs = 1, .video_timing = {
            .h_size = TD_H, .v_size = TD_W, .hsync_pulse_width = 50,
            .hsync_back_porch = 150, .hsync_front_porch = 50,
            .vsync_pulse_width = 40, .vsync_back_porch = 120, .vsync_front_porch = 80,
        },
    };
    CHECK(esp_lcd_new_panel_dpi(dsi, &dpi, p));
    return esp_lcd_panel_init(*p);
}

esp_err_t td_brightness(unsigned percent)
{
    if (!dbi || percent > 100) return ESP_ERR_INVALID_STATE;
    const uint8_t level = percent * 255 / 100;
    return esp_lcd_panel_io_tx_param(dbi, 0x51, &level, 1);
}

static esp_err_t read_gt(uint32_t addr, uint8_t *out, size_t len)
{
    uint8_t a[] = {addr>>24, addr>>16, addr>>8, addr};
    return i2c_master_transmit_receive(gt, a, 4, out, len, 12);
}
static uint16_t u16(const uint8_t *p) { return p[0] | (uint16_t)p[1] << 8; }
static bool valid(const uint8_t *p, size_t len)
{
    uint16_t sum=0;
    for (size_t i=0; i+2<len; ++i) sum += p[i];
    return sum == u16(p+len-2);
}

esp_err_t td_touch_init(void)
{
    CHECK(device(0x5d, &gt));
    uint8_t b[1024];
    CHECK(read_gt(0x10014, b, 28));
    if (!valid(b,28) || memcmp(b+10, "9895", 4)) return ESP_ERR_INVALID_RESPONSE;
    CHECK(read_gt(0x10070, b, 2));
    size_t n = u16(b);
    if (n < 87 || n > sizeof(b)) return ESP_ERR_INVALID_SIZE;
    CHECK(read_gt(0x10070, b, n));
    if (!valid(b,n)) return ESP_ERR_INVALID_CRC;
    size_t offset=32;
    for (unsigned i=0;i<5;++i) {
        if (offset >= n-2) return ESP_ERR_INVALID_SIZE;
        offset += 1 + 2*b[offset];
    }
    if (offset+48 > n-2) return ESP_ERR_INVALID_SIZE;
    report = u16(b+offset+44) | (uint32_t)u16(b+offset+46)<<16;
    ESP_LOGI(TAG,"GT9895 report %lx", (unsigned long)report);
    return report ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

// The expansion header is a third bus. Both hardware controllers are
// already assigned (display and codec). Use open drain like LakeShark.
enum { KEY_SDA=46, KEY_SCL=45, KEY_INT=48, KEY_ADDR=0x34 };
static bool keyboard;
static int64_t key_check, probe_after;
static bool down[70];
static void key_data(int v) { gpio_set_level(KEY_SDA,v); esp_rom_delay_us(2); }
static void key_clock(int v) { gpio_set_level(KEY_SCL,v); esp_rom_delay_us(5); }
static void key_start(void) { key_data(1); key_clock(1); key_data(0); key_clock(0); }
static void key_stop(void) { key_data(0); key_clock(1); key_data(1); }

static bool key_write(unsigned byte)
{
    for (int i=7;i>=0;--i) {
        key_data((byte>>i)&1);
        key_clock(1); key_clock(0);
    }
    key_data(1); key_clock(1);
    bool ack=!gpio_get_level(KEY_SDA);
    key_clock(0);
    return ack;
}

static bool key_reg(unsigned reg, int val)
{
    key_start();
    bool ok=key_write(KEY_ADDR<<1) && key_write(reg) && key_write(val);
    key_stop();
    return ok;
}

static int key_read(unsigned reg)
{
    key_start();
    bool ok=key_write(KEY_ADDR<<1) && key_write(reg);
    key_start();
    if (!ok || !key_write((KEY_ADDR<<1)|1)) { key_stop(); return -1; }
    key_data(1);
    int byte=0;
    for (int i=0;i<8;++i) {
        key_clock(1);
        byte=(byte<<1)|gpio_get_level(KEY_SDA);
        key_clock(0);
    }
    key_clock(1); key_clock(0); // NACK
    key_stop();
    return byte;
}

static bool key_start_matrix(void)
{
    if (!gpio_get_level(KEY_SDA) || !gpio_get_level(KEY_SCL)) return false;
    if (!key_reg(0x1d,0x7f) || !key_reg(0x1e,0xff) || !key_reg(0x1f,3)) return false;
    int count=key_read(3);
    if (count<0) return false;
    for (int i=0;i<(count&15);i++) if (key_read(4)<0) return false;
    if (!key_reg(2,15) || !key_reg(1,1) || key_read(0x1d)!=0x7f || key_read(0x1f)!=3) return false;
    ESP_LOGI(TAG,"TCA8418 ready, verified 7x10 matrix on 46/45");
    return true;
}

void td_keyboard_init(void)
{
    const gpio_config_t io={.pin_bit_mask=(1ULL<<KEY_SDA)|(1ULL<<KEY_SCL),
        .mode=GPIO_MODE_INPUT_OUTPUT_OD,.pull_up_en=GPIO_PULLUP_ENABLE};
    if (gpio_config(&io)!=ESP_OK) return;
    key_data(1); key_clock(1);
    gpio_set_direction(KEY_INT,GPIO_MODE_INPUT);
    gpio_set_pull_mode(KEY_INT,GPIO_PULLUP_ONLY);
    keyboard=key_start_matrix();
    probe_after=esp_timer_get_time()+2000000;
    if (!keyboard) ESP_LOGI(TAG,"No TCA8418 on header");
}

static void key_event(unsigned event)
{
    unsigned k=event&127;
    if (k && k<=70) down[k-1]=(event&128)!=0;
}

#ifdef LAKESHARK_XASH_DIAGNOSTICS
void td_test_key(unsigned event) { key_event(event); }
#endif

static void key_scan(int64_t now)
{
    if (!keyboard) {
        if (now>=probe_after) {
            keyboard=key_start_matrix();
            probe_after=now+2000000;
        }
        return;
    }
    if (now<key_check && gpio_get_level(KEY_INT)) return;
    key_check=now+250000;
    int count=key_read(3);
    if (count<0 || (count&15)>10) goto lost;
    if (!(count&15) && gpio_get_level(KEY_INT)) return;
    int flags=key_read(2);
    if (flags<0 || (flags&8)) goto lost;
    for (int i=0;i<(count&15);++i) {
        int event=key_read(4);
        if (event<0) goto lost;
        key_event(event);
    }
    if (key_reg(2,1)) return;
lost:
    memset(down,0,sizeof(down));
    keyboard=false;
    probe_after=now+500000;
}

// Row*10 + column on the LilyGO matrix. Keep every physical key separate
// (including the three switches under the space bar) for simultaneous holds.
static pad_state keys(bool menu)
{
    pad_state k={.dual=true};
    bool space=down[54]||down[55]||down[56], enter=down[63]||down[65];
    bool esc=down[10]||down[11];
    if (menu) {
        if (down[49]||down[21]) k.held|=XB_UP;
        if (down[59]||down[32]) k.held|=XB_DOWN;
        if (down[58]||down[31]) k.held|=XB_LEFT;
        if (down[67]||down[33]) k.held|=XB_RIGHT;
        if (enter||space) k.held|=XB_A;
        if (esc||down[62]) k.held|=XB_B;
    } else {
        k.lx=down[33]-down[31]; k.ly=down[21]-down[32]; // WASD
        k.rx=down[67]-down[58]; k.ry=down[49]-down[59]; // arrows
        if (esc||down[29]) k.held|=XB_START;
        if (space) k.held|=XB_A;
        if (down[43]) k.held|=XB_B;
        if (down[23]) k.held|=XB_X;
        if (down[22]) k.held|=XB_Y;
        if (down[48]||down[37]||enter) k.held|=XB_RT;
        if (down[40]||down[38]) k.held|=XB_LT;
        if (down[34]) k.held|=XB_UP;
        if (down[52]) k.held|=XB_DOWN;
        if (down[20]) k.held|=XB_R3;
        if (down[53]) k.held|=XB_RB;
    }
    return k;
}

// Touch never synthesizes movement or action buttons. Two fingers pause,
// and must lift before the pause screen accepts a selection.
typedef struct { int x,y,id; } finger_t;
static int pointer_x, pointer_y, mode=-1;
static bool pointer_down, wait_release;
static int pan_id=-1, pan_x, pan_y;
static unsigned prior_keys;
static int64_t last_report;

static void gesture(const finger_t *p,int count,bool menu,float *yaw,float *pitch,pad_state *pad)
{
    pointer_down=false;
    if (count!=1) {
        pan_id=-1;
        if (!count) wait_release=false;
        else if (!wait_release) {
            wait_release=true;
            if (!menu) pad->pressed|=XB_START;
        }
        return;
    }
    if (wait_release) return;
    int x=p->x,y=p->y;
    if (menu) {
        if (x>=TD_SIDE && x<TD_W-TD_SIDE && y>=TD_TOP && y<TD_H-TD_TOP) {
            pointer_down=true;
            pointer_x=(x-TD_SIDE)*GAME_WIDTH/TD_VIEW_W;
            pointer_y=(y-TD_TOP)*GAME_HEIGHT/TD_VIEW_H;
        }
    } else {
        if (p->id==pan_id) {
            *yaw-=(x-pan_x)*.15f;
            *pitch+=(y-pan_y)*.15f;
        }
        pan_x=x; pan_y=y; pan_id=p->id;
    }
}


static int contacts(finger_t *out)
{
    uint8_t p[90];
    if (!report || read_gt(report,p,1)!=ESP_OK) return -1;
    // Idle is distinct from a release. Stationary contacts can stop reporting.
    if (!p[0]) return -2;
    if (read_gt(report,p,8)!=ESP_OK || !p[0]) return -1;
    unsigned n=p[2]&15;
    if (!valid(p,8) || n>10) return -1;
    if (!(p[0]&0x80)) n=0;
    if (n && read_gt(report+8,p,n*8+2)!=ESP_OK) return -1;
    const uint8_t ack[]={report>>24,report>>16,report>>8,report,0};
    if (i2c_master_transmit(gt,ack,sizeof(ack),12)!=ESP_OK) return -1;
    if (n && !valid(p,n*8+2)) return -1;
    unsigned seen=0;
    for (int i=0;i<n;++i) {
        const uint8_t *q=p+i*8;
        const unsigned id=q[0]>>4;
        if (seen & (1u<<id)) return -1;
        seen |= 1u<<id;
        const int x=u16(q+2)*TD_H/1060, y=u16(q+4)*TD_W/2400;
        out[i]=(finger_t){y>=TD_W ? 0 : TD_W-1-y, x>=TD_H ? TD_H-1 : x, id};
    }
    return n;
}

#ifdef LAKESHARK_XASH_DIAGNOSTICS
// The serial test runner can hold two contacts through the same gesture code.
// Expire them even when a host disconnects without sending a release.
static finger_t test_fingers[2];
static int64_t test_until[2];

void td_test_contact(int id, int x, int y)
{
    if (id < 0 || id >= 2 || x >= TD_W || y >= TD_H) return;
    test_fingers[id] = (finger_t){x, y, id};
    test_until[id] = x < 0 || y < 0 ? 0 : esp_timer_get_time() + 1800000;
}
#endif

static finger_t sample[10];
static int sampled_count;
static bool sampled;

void td_poll(void)
{
    // Frame redraws without a corresponding input tick must not consume
    // a second report and lose the first press or release.
    if (sampled) return;
    sampled_count = contacts(sample);
    sampled = true;
}

pad_state td_input(bool menu,bool title,float *yaw,float *pitch)
{
    int next=menu+title;
    if (mode!=next) {
        if (pointer_down || pan_id>=0) wait_release=true;
        pan_id=-1;
        pointer_down=false;
        mode=next;
    }
    td_finish_poll();
    if (!sampled) td_poll();
    finger_t *p=sample;
    int n=sampled_count;
    sampled=false;
    const int64_t now=esp_timer_get_time();
#ifdef LAKESHARK_XASH_DIAGNOSTICS
    static bool injecting;
    int added = 0;
    if (n <= 0) {
        for (int i=0; i<2; ++i)
            if (test_until[i] > now) p[added++] = test_fingers[i];
        if (added || injecting) n = added;
    }
    injecting = added != 0;
#endif
    key_scan(now);
    pad_state pad=keys(menu);
    pad.pressed=pad.held & ~prior_keys;
    if ((prior_keys&XB_START) && menu) pad.pressed &= ~XB_B;
    if ((prior_keys&XB_B) && !menu) pad.pressed &= ~XB_START;
    prior_keys=pad.held;
    if (n>=0) {
        last_report=now;
        gesture(p,n,menu,yaw,pitch,&pad);
    } else if (n==-2) {
        last_report=now;
    } else if (now-last_report>220000) {
        gesture(NULL,0,menu,yaw,pitch,&pad);
    }
    return pad;
}

bool td_pointer(int *x,int *y)
{
    *x=pointer_x; *y=pointer_y;
    return pointer_down;
}

// Render HUD messages at native panel resolution. Each source buffer owns
// its glyphs until the presenter finishes rotating and scaling that frame.
typedef struct { int16_t x,y; uint16_t ink; uint8_t ch, scale; } letter_t;
typedef struct { unsigned count; letter_t text[384]; } line_list;
static line_list message, submitted[2];

int td_glyph(int x,int y,int ch,int r,int g,int b,int width,int height)
{
    if (width<=0 || height<=0 || message.count>=384) return 0;
    if (ch==' ' || x<0 || y<0 || x>=width || y>=height) return 1;
    message.text[message.count++]=(letter_t){
        TD_SIDE+x*TD_VIEW_W/width, TD_TOP+y*TD_VIEW_H/height,
        ((r&248)<<8)|((g&252)<<3)|((b&255)>>3), ch, 2};
    return 1;
}

// Menu coordinates are in the game viewport but glyphs bypass the scaler.
void td_label(int x,int y,const char *s,int scale,uint16_t color)
{
    int u=TD_SIDE+x*TD_VIEW_W/GAME_WIDTH;
    int v=TD_TOP+y*TD_VIEW_H/GAME_HEIGHT;
    for (; *s && message.count<384; ++s, u+=8*scale) {
        if (*s!=' ') message.text[message.count++]=(letter_t){u,v,color,*s,scale};
    }
}

void td_clear_text(void) { message.count=0; }

void td_submit_text(unsigned slot)
{
    submitted[slot].count=message.count;
    if (message.count) memcpy(submitted[slot].text,message.text,message.count*sizeof(letter_t));
    message.count=0;
}

void td_draw_text(uint16_t *frame,unsigned slot)
{
    const line_list *list=&submitted[slot];
    if (!list->count) return;
    const ls_font_t *font=&ls_font_mono_13;
    int left=TD_W,right=0;
    for (unsigned i=0;i<list->count;i++) {
        int x=list->text[i].x;
        if (x<left) left=x;
        int end=x+10*list->text[i].scale+4;
        if (end>right) right=end;
    }
    // Invalidate stale CPU lines before blending over PPA output.
    // 8 columns of 568 RGB565 pixels occupy exactly 71 cache lines.
    // M2C must cover whole lines, unlike the C2M-only margin writes.
    left &= ~7;
    right = (right+7)&~7;
    if (right>TD_W) right=TD_W;
    uint16_t *base=frame+(TD_W-right)*TD_H;
    size_t bytes=(right-left)*TD_H*sizeof(*base);
    if (esp_cache_msync(base,bytes,ESP_CACHE_MSYNC_FLAG_DIR_M2C)!=ESP_OK) return;
    for (int shadow=1;shadow>=0;--shadow) for(unsigned i=0;i<list->count;i++) {
        const letter_t *c=&list->text[i];
        const ls_font_glyph_t *g=ls_font_glyph(font,c->ch);
        if (!g || !c->ink) continue;
        const uint8_t *bits=font->bitmap+g->bitmap_index;
        int top=font->cell_h-font->base_line-g->box_h-g->ofs_y;
        for(int j=0;j<g->box_h;j++) for(int k=0;k<g->box_w;k++) {
            unsigned pos=j*g->box_w+k;
            unsigned coverage=(pos&1)?bits[pos/2]&15:bits[pos/2]>>4;
            if (coverage<5) continue;
            int size=c->scale;
            int u=c->x+size*(g->ofs_x+k)+3+2*shadow;
            int v=c->y+size*(top+j)+5+2*shadow;
            if (u<left || u+size>right || v<0 || v+size>TD_H) continue;
            uint16_t *dst=frame+(TD_W-1-u)*TD_H+v;
            for (int dx=0;dx<size;++dx)
                for (int dy=0;dy<size;++dy) dst[dy-dx*TD_H]=shadow?0:c->ink;
        }
    }
    esp_cache_msync(base,bytes,ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}
