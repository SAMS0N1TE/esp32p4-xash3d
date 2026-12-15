"""Compile the production GT9895 decoder and controls with a simulated I2C bus."""
from pathlib import Path
import subprocess
import tempfile
import os
import sys

root = Path(__file__).resolve().parents[1]
main = root / 'half-life/app/main'
src = (main / 'tdisplay.c').read_text(encoding='utf8')
pad = (root / 'common/pad.h').read_text(encoding='utf8')
header = (main / 'tdisplay.h').read_text(encoding='utf8')
options = (main / 'td_menu.c').read_text(encoding='utf8')
options_header = (main / 'td_menu.h').read_text(encoding='utf8')
prefix = r'''
#include <stdio.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <assert.h>
#include <string.h>
#include "ls_font.h"
#define LAKESHARK_XASH_DIAGNOSTICS 1
#define GAME_WIDTH 200
#define GAME_HEIGHT 120
#define ESP_OK 0
#define esp_cache_msync(p,len,flags) (assert((len)%128==0),0)
#define i2c_master_transmit(dev,bytes,len,timeout) ((void)(bytes),0)
static uint32_t report=1;
static uint8_t data[90];
static int64_t now;
static bool down[70];
static void key_scan(int64_t t) { (void)t; }
#define ESP_CACHE_MSYNC_FLAG_DIR_M2C 0
#define ESP_CACHE_MSYNC_FLAG_DIR_C2M 0
#define ESP_CACHE_MSYNC_FLAG_UNALIGNED 0
static void td_finish_poll(void) {}
static int64_t esp_timer_get_time(void) { return now; }
static int read_gt(uint32_t a,uint8_t *p,size_t n) {
    assert(a>=report && a-report+n<=sizeof(data));
    memcpy(p,data+a-report,n);
    return 0;
}
'''
tests = r'''
static void store16(uint8_t *p,unsigned n) { p[0]=n; p[1]=n>>8; }
static void checksum(uint8_t *p,int len) {
    unsigned s=0;
    for(int i=0;i<len-2;++i) s+=p[i];
    store16(p+len-2,s);
}
static void frame(const finger_t *f,int n) {
    memset(data,0,sizeof(data));
    data[0]=128;
    data[2]=n;
    checksum(data,8);
    for(int i=0;i<n;++i) {
        uint8_t *p=data+8+8*i;
        p[0]=f[i].id<<4;
        store16(p+2,(f[i].y*1060+TD_H-1)/TD_H);
        store16(p+4,((TD_W-1-f[i].x)*2400+TD_W-1)/TD_W);
    }
    checksum(data+8,n*8+2);
}
static uint16_t pixels[TD_W*TD_H+2];
static void export_frame(const char *file) {
    FILE *fp=fopen(file,"wb");
    assert(fp);
    for(int y=0;y<TD_H;++y) for(int x=0;x<TD_W;++x) {
        unsigned c=pixels[1+(TD_W-1-x)*TD_H+y];
        fputc((c&31)*255/31,fp);
        fputc(((c>>5)&63)*255/63,fp);
        fputc((c>>11)*255/31,fp);
    }
    fclose(fp);
}
static void video_test(void) {
    td_load_options();
    td_open_options();
    assert(preset()==1 && td_video.flags==23);
    td_edit_options(XB_RIGHT,false,0,0);
    assert(preset()==2 && td_video.flags==31 && td_video.detail==2);
    td_edit_options(XB_B,false,0,0);
    assert(!td_options_open && generation==1);
    td_open_options();
    td_edit_options(0,true,185,25);
    assert(preset()==0 && td_video.detail==0);
    td_edit_options(0,true,170,10);
    assert(!td_options_open && generation==2);
    // Truncated newer record must fall back to the older, valid one.
    FILE *f=fopen(paths[0],"wb");
    assert(f);
    fputc(0,f);
    fclose(f);
    generation=0;
    td_load_options();
    assert(generation==1 && preset()==2);
    td_open_options();
    for(int i=1;i<=7;i++) {
        td_options old=td_video;
        td_edit_options(0,true,185,26+i*12);
        assert(memcmp(&old,&td_video,sizeof(old)));
        td_edit_options(0,true,120,26+i*12);
        assert(!memcmp(&old,&td_video,sizeof(old)));
    }
    td_edit_options(XB_B,false,0,0);
    assert(!td_options_open && generation==1);
}
int main(int argc,char **argv) {
    video_test();
    float yaw=0,pitch=0;
    int x,y;
    finger_t f[]={{84,312,7},{800,300,2}};
    frame(f,1);
    td_poll();
    data[0]=0;
    td_poll();
    pad_state pad=td_input(false,false,&yaw,&pitch);
    assert(!pad.pressed && !pad.held);
    f[0].x+=80; f[0].y+=40;
    frame(f,1);
    pad=td_input(false,false,&yaw,&pitch);
    assert(!pad.lx && !pad.ly && !pad.held && yaw==-12 && pitch==6);
    frame(f,2);
    assert(td_input(false,false,&yaw,&pitch).pressed==XB_START);
    assert(!td_input(false,false,&yaw,&pitch).pressed);
    frame(f+1,1);
    td_input(true,false,&yaw,&pitch);
    assert(!td_pointer(&x,&y));
    frame(NULL,0);
    td_input(true,true,&yaw,&pitch);
    finger_t corner={TD_W-TD_SIDE-1,TD_H-TD_TOP-1,1};
    frame(&corner,1);
    td_input(true,true,&yaw,&pitch);
    assert(td_pointer(&x,&y) && x==199 && y==119);
    corner=(finger_t){TD_SIDE,TD_TOP,1};
    frame(&corner,1);
    td_input(true,true,&yaw,&pitch);
    assert(td_pointer(&x,&y) && !x && !y);
    memset(pixels,0,sizeof(pixels));
    pixels[0]=pixels[TD_W*TD_H+1]=123;
    if(argc>1) export_frame(argv[1]);
    for(int i=0;i<28;++i)
        assert(td_glyph(48+i*8,80,"Black Mesa Research Facility"[i],255,255,255,320,192));
    td_submit_text(0);
    td_draw_text(pixels+1,0);
    if(argc>2) export_frame(argv[2]);
    int lit=0;
    for(int i=0;i<TD_W*TD_H;++i) if(pixels[1+i]) {
        assert(i/TD_H>=TD_SIDE && i/TD_H<TD_W-TD_SIDE);
        ++lit;
    }
    assert(lit>500);
    assert(pixels[0]==123 && pixels[TD_W*TD_H+1]==123);
    data[12]^=1;
    now+=300000;
    td_input(true,true,&yaw,&pitch);
    assert(!td_pointer(&x,&y));
    f[0].id=f[1].id;
    frame(f,2);
    assert(contacts(f)==-1);
    frame(NULL,0);
    td_input(false,false,&yaw,&pitch);
    f[0]=(finger_t){0,0,1};
    frame(f,1);
    assert(!td_input(false,false,&yaw,&pitch).pressed);
    frame(NULL,0);
    td_input(false,false,&yaw,&pitch);
    data[0]=0;
    td_test_contact(0,1100,300);
    td_input(false,false,&yaw,&pitch);
    td_test_contact(0,1180,300);
    td_test_key(128+22); // W
    td_test_key(128+34); // D
    td_test_key(128+55); td_test_key(128+56); td_test_key(55);
    pad=td_input(false,false,&yaw,&pitch);
    assert(pad.lx==1 && pad.ly==1 && pad.pressed==XB_A && yaw==-24);
    td_test_key(22); td_test_key(34); td_test_key(56);
    pad=td_input(false,false,&yaw,&pitch);
    assert(!pad.lx && !pad.ly && !pad.held);
    td_test_key(128+11);
    assert(td_input(false,false,&yaw,&pitch).pressed==XB_START);
    assert(!td_input(true,false,&yaw,&pitch).pressed);
    td_test_key(11);
    td_input(true,false,&yaw,&pitch);
    td_test_key(128+64);
    assert(td_input(true,false,&yaw,&pitch).pressed==XB_A);
    td_test_key(64);
    td_input(true,false,&yaw,&pitch);
    // The escape that leaves a menu must not immediately reopen it.
    td_test_key(128+12);
    assert(td_input(true,false,&yaw,&pitch).pressed==XB_B);
    assert(!td_input(false,false,&yaw,&pitch).pressed);
    td_test_key(12);
    td_input(false,false,&yaw,&pitch);
    const int matrix[][2]={
        {10,XB_START},{11,XB_START},{29,XB_START},{54,XB_A},{55,XB_A},{56,XB_A},
        {43,XB_B},{23,XB_X},{22,XB_Y},{48,XB_RT},{37,XB_RT},{63,XB_RT},{65,XB_RT},
        {40,XB_LT},{38,XB_LT},{34,XB_UP},{52,XB_DOWN},{20,XB_R3},{53,XB_RB},
    };
    for (size_t i=0;i<sizeof(matrix)/sizeof(matrix[0]);++i) {
        int code=matrix[i][0]+1;
        td_test_key(code|128);
        assert(td_input(false,false,&yaw,&pitch).pressed==matrix[i][1]);
        assert(!td_input(false,false,&yaw,&pitch).pressed);
        td_test_key(code);
        assert(!td_input(false,false,&yaw,&pitch).held);
    }
    td_test_key(128+50); td_test_key(128+68);
    pad=td_input(false,false,&yaw,&pitch);
    assert(pad.rx==1 && pad.ry==1 && !pad.held);
    assert(keys(true).held==(XB_UP|XB_RIGHT));
    td_test_key(50); td_test_key(68);
    td_test_key(128+32); td_test_key(128+34);
    assert(!keys(false).lx);
    td_test_key(32); td_test_key(34);
    td_test_key(0); td_test_key(255);
    assert(!keys(false).held);
    // Menu glyphs use the native rasterizer at multiple scales.
    td_label(12,7,"H A L F - L I F E",5,0xffbd);
    td_label(10,44,"Texture dither",3,0xfd87);
    td_label(199,119,"X",5,0xffff);
    td_submit_text(0);
    td_draw_text(pixels+1,0);
    assert(pixels[0]==123 && pixels[TD_W*TD_H+1]==123);
    assert(submitted[0].count==23);
    // Blank frames must not carry glyphs from an older submission.
    for (int i=0;i<400;++i)
        td_glyph(319,191,'P',255,255,255,320,192);
    td_submit_text(1);
    td_draw_text(pixels+1,1);
    assert(pixels[0]==123 && pixels[TD_W*TD_H+1]==123);
    td_submit_text(0);
    assert(!submitted[0].count);
    puts("PASS: reports, pan, pause, matrix chords, native text, video presets and save recovery");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / 'test.c'
    exe = Path(tmp) / 'test.exe'
    font = root / 'components/ui_font'
    test.write_text(prefix + pad[pad.index('enum {'):pad.index('typedef enum')] +
                    header[header.index('enum {'):header.index('esp_err_t')] +
                    src[src.index('static uint16_t u16'):src.index('esp_err_t td_touch_init')] +
                    src[src.index('static void key_event('):src.index('static void key_scan(')] +
                    src[src.index('// Row*10'):] +
                    '\n#include <stddef.h>\n#define ESP_LOGI(...)\n#define ESP_LOGW(...)\n'
                    '#define mkdir(...) 0\n#define XASH_SAVE_ROOT "' + Path(tmp).as_posix() + '"\n'
                    'static uint32_t esp_crc32_le(uint32_t n,const uint8_t *p,size_t len) {'
                    'while(len--) n=n*33+*p++; return n;}\n' +
                    options_header[options_header.index('enum {'):] +
                    options[options.index('enum { AMBER'):options.index('void td_draw_options')]
                    .replace('checksum(', 'video_checksum(') + tests, encoding='utf8')
    subprocess.run([os.getenv('CC', 'gcc'), '-std=c11', '-O2', '-I', str(font),
                    str(test), str(font / 'ls_font_mono_13.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe), *sys.argv[1:]], check=True)
