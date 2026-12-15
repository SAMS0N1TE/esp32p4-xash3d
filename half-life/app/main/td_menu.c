#include "td_menu.h"
#include "tdisplay.h"
#include "display.h"
#include "ui_draw.h"
#include "xash_esp32.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_crc.h"
#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

_Static_assert(GAME_WIDTH == 200 && GAME_HEIGHT == 120, "T-Display menu layout");
enum { AMBER=0xfd87, WHITE=0xffbd, FADED=0x9cf2, BASE=TD_LIGHTS|TD_CULL|TD_HANDS };
enum { PRESET, DETAIL, FILTER, LIGHTS, CULL, HANDS, SHADOWS, COUNTER, BACK };
static const td_options presets[] = {{BASE^TD_LIGHTS,0,0}, {BASE,1,0}, {BASE|TD_DITHER,2,0}};
td_options td_video={BASE|TD_LIFT,1,0};
bool td_options_open;
static int row;
static bool save_failed;

// Alternate small records so a reset while writing leaves the previous selection usable.
typedef struct { uint32_t generation; td_options video; uint8_t version; uint32_t crc; } record;
static const char *const paths[]={XASH_SAVE_ROOT "/video-a.dat", XASH_SAVE_ROOT "/video-b.dat"};
static uint32_t generation;
static td_options saved_video;
static uint32_t checksum(const record *r)
{
    return esp_crc32_le(0,(const uint8_t *)r,offsetof(record,crc));
}

void td_load_options(void)
{
    for (int i=0;i<2;++i) {
        FILE *f=fopen(paths[i],"rb");
        if (!f) continue;
        record r;
        bool ok=fread(&r,sizeof(r),1,f)==1;
        fclose(f);
        if (ok && r.version==1 && r.crc==checksum(&r) && r.generation>generation &&
            r.video.flags<32 && r.video.detail<=2 && r.video.fps<=2) {
            generation=r.generation;
            td_video=r.video;
        }
    }
    saved_video=td_video;
    ESP_LOGI("video","Loaded %u flags=%u detail=%u fps=%u",(unsigned)generation,
             td_video.flags,td_video.detail,td_video.fps);
}

static bool save_options(void)
{
    if (!memcmp(&saved_video,&td_video,sizeof(td_video))) return true;
    record r={generation+1,td_video,1,0};
    r.crc=checksum(&r);
    mkdir(XASH_SAVE_ROOT,0777);
    FILE *f=fopen(paths[r.generation&1],"wb");
    if (!f) return false;
    bool ok=fwrite(&r,sizeof(r),1,f)==1;
    if (fclose(f)!=0 || !ok) return false;
    generation=r.generation;
    saved_video=td_video;
    ESP_LOGI("video","Saved %u flags=%u detail=%u fps=%u",(unsigned)generation,
             td_video.flags,td_video.detail,td_video.fps);
    return true;
}

static int preset(void)
{
    for (int i=0;i<3;++i)
        if ((td_video.flags & ~TD_LIFT)==presets[i].flags && td_video.detail==presets[i].detail)
            return i;
    return 3;
}

void td_open_options(void)
{
    td_options_open=true;
    save_failed=false;
    row=PRESET;
}

void td_edit_options(unsigned keys,bool tap,int x,int y)
{
    if (keys & XB_UP) row=(row+BACK)%(BACK+1);
    if (keys & XB_DOWN) row=(row+1)%(BACK+1);
    if (tap) {
        if (y<20) {
            if (x<145) return;
            row=BACK;
        } else if (y<116) row=(y-20)/12;
        else return;
    }
    if ((keys & XB_B) || (row==BACK && (tap || (keys & XB_A)))) {
        if (!save_failed && !save_options()) {
            save_failed=true;
            row=BACK;
            ESP_LOGW("video","Could not save video preferences");
        } else td_options_open=false;
        return;
    }
    if (row==BACK || (!tap && !(keys & (XB_LEFT|XB_RIGHT|XB_A)))) return;
    int step=(keys & XB_LEFT) || (tap && x>=111 && x<135) ? 2 : 1;
    save_failed=false;
    switch (row) {
    case PRESET: {
        int i=preset();
        i=i==3 ? 1 : (i+step)%3;
        td_video.detail=presets[i].detail;
        td_video.flags=presets[i].flags | (td_video.flags & TD_LIFT);
        break;
    }
    case DETAIL: td_video.detail=(td_video.detail+step)%3; break;
    case FILTER: td_video.flags^=TD_DITHER; break;
    case LIGHTS: td_video.flags^=TD_LIGHTS; break;
    case CULL: td_video.flags^=TD_CULL; break;
    case HANDS: td_video.flags^=TD_HANDS; break;
    case SHADOWS: td_video.flags^=TD_LIFT; break;
    case COUNTER: td_video.fps=(td_video.fps+step)%3; break;
    }
}

void td_draw_options(uint16_t *fb)
{
    static const char *const names[]={"Preset","World textures","Texture dither","Dynamic lights",
                                     "Cull hidden models","Viewmodel","Shadows","FPS counter"};
    static const char *const modes[]={"Fast","Balanced","Quality","Custom"};
    static const char *const textures[]={"Low","Normal","Sharp"};
    static const char *const counters[]={"Off","FPS","FPS + ms"};
    unsigned f=td_video.flags;
    const char *values[]={modes[preset()],textures[td_video.detail],f&TD_DITHER?"On":"Off",
                          f&TD_LIGHTS?"On":"Off",f&TD_CULL?"On":"Off",f&TD_HANDS?"On":"Off",
                          f&TD_LIFT?"Lifted":"Original",counters[td_video.fps]};
    ui_rect(fb,0,0,200,120,0x2123);
    td_label(8,4,save_failed?"Save failed - session only":"OPTIONS   /   VIDEO",save_failed?2:3,AMBER);
    ui_rect(fb,150,2,46,15,row==BACK?0x83a3:0x4245);
    td_label(156,4,"< Back",3,WHITE);
    ui_rect(fb,5,18,190,1,0x7369);
    for (int i=0;i<BACK;++i) {
        int y=20+i*12;
        bool active=i==row;
        ui_rect(fb,5,y,190,11,active?0x59e2:0x3185);
        if (active) ui_rect(fb,5,y,2,11,AMBER);
        td_label(10,y,names[i],3,active?AMBER:WHITE);
        td_label(119,y,"<",3,AMBER);
        td_label(155-(int)strlen(values[i])*8/3,y,values[i],3,WHITE);
        td_label(186,y,">",3,AMBER);
    }
}

// The Steam 800x600 tiles may be solid black. Use a 2560x1536 crop of
// the owner's 3840x1600 artwork. One 256x256 BGR tile yields 20x20 pixels.
static bool tile(uint16_t *fb,int col,int line,uint8_t *data)
{
    char path[96];
    snprintf(path,sizeof(path),XASH_ASSET_ROOT "/valve/resource/background/21_9_%d_%c_loading.tga",
             line+1,'d'+col);
    FILE *file=fopen(path,"rb");
    if (!file) return false;
    uint8_t h[18];
    bool ok=fread(h,1,sizeof(h),file)==sizeof(h) && !h[0] && !h[1] && h[2]==2 &&
            !h[12] && h[13]==1 && !h[14] && h[15]==1 && h[16]==24 && !(h[17]&0xd0) &&
            fread(data,256*256*3,1,file)==1;
    fclose(file);
    if (!ok) return false;
    for (int y=0;y<20;y++) for (int x=0;x<20;x++) {
        int dx=col*20+x;
        unsigned gain=dx<120?160+2*dx:400;
        unsigned rgb[3]={0};
        for (int j=0;j<4;j++) for (int i=0;i<4;i++) {
            int u=((4*x+i)*16+8)/5, v=((4*y+j)*16+8)/5;
            const uint8_t *src=data+3*((h[17]&32?v:255-v)*256+u);
            for (int k=0;k<3;k++) rgb[k]+=src[k];
        }
        for (int k=0;k<3;k++) {
            rgb[k]=rgb[k]*gain>>12;
            if (rgb[k]>255) rgb[k]=255;
        }
        fb[(20*line+y)*200+dx]=((rgb[2]>>3)<<11)|((rgb[1]>>2)<<5)|(rgb[0]>>3);
    }
    return true;
}

uint16_t *td_background(void)
{
    const char path[]=XASH_SAVE_ROOT "/title-v1.rgb";
    const size_t bytes=GAME_WIDTH*GAME_HEIGHT*sizeof(uint16_t);
    uint16_t *fb=heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM);
    if (!fb) return NULL;
    uint32_t crc;
    FILE *cache=fopen(path,"rb");
    if (cache) {
        bool valid=fread(fb,bytes,1,cache)==1 && fread(&crc,sizeof(crc),1,cache)==1 &&
                   esp_crc32_le(0,(const uint8_t *)fb,bytes)==crc;
        fclose(cache);
        if (valid) {
            ESP_LOGI("video","Loaded cached title");
            return fb;
        }
    }
    // Give feedback on the first run while reading the source tiles.
    uint16_t *loading=game_display_buffer();
    ui_rect(loading,0,0,GAME_WIDTH,GAME_HEIGHT,0x1082);
    td_label(12,42,"H A L F - L I F E",5,WHITE);
    td_label(13,64,"Loading menu...",3,AMBER);
    if (game_display_present()==ESP_OK && game_display_wait_visible()==ESP_OK)
        game_display_brightness(xash_brightness());
    uint8_t *data=heap_caps_malloc(256*256*3,MALLOC_CAP_SPIRAM);
    bool ok=data!=NULL;
    for (int line=0;ok && line<6;line++)
        for (int col=0;ok && col<10;col++) ok=tile(fb,col,line,data);
    free(data);
    if (!ok) { free(fb); return NULL; }
    mkdir(XASH_SAVE_ROOT,0777);
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0666);
    if (fd>=0) {
        crc=esp_crc32_le(0,(const uint8_t *)fb,bytes);
        bool written=write(fd,fb,bytes)==(ssize_t)bytes && write(fd,&crc,sizeof(crc))==sizeof(crc);
        if (close(fd)!=0 || !written) unlink(path);
    }
    return fb;
}

void td_draw_title(uint16_t *fb,const uint16_t *background,bool saved,int selected)
{
    const char *labels[]={"New Game","Continue","Hazard Course","Options","Quit to LakeShark"};
    if (background) memcpy(fb,background,200*120*2);
    else ui_rect(fb,0,0,200,120,0x2123);
    td_label(12,7,"H A L F - L I F E",5,WHITE);
    for (int i=0;i<5;i++) {
        int y=30+17*i;
        if (i==selected) ui_rect(fb,7,y+3,2,10,AMBER);
        td_label(13,y,labels[i],4,i==1 && !saved?FADED:i==selected?AMBER:WHITE);
    }
    td_label(117,109,"Two fingers to pause",2,WHITE);
}
