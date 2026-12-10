#include "ui_fonts.h"
#include "aqm_resources.h"
#include "lvgl.h"
#include <stdint.h>
#include <string.h>

LV_FONT_DECLARE(ui_font_10);
_Static_assert(LV_FONT_FMT_TXT_LARGE == 1, "External fonts require large descriptors");
_Static_assert(sizeof(lv_font_fmt_txt_glyph_dsc_t) == 16, "External glyph ABI changed");
static lv_font_fmt_txt_dsc_t descriptions[5];
static lv_font_fmt_txt_cmap_t maps[5];
#define FONT(S,I,H,B) const lv_font_t ui_font_##S = { \
    .get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap=lv_font_get_bitmap_fmt_txt, \
    .line_height=H, .base_line=B, .underline_position=-2, .underline_thickness=1, \
    .dsc=&descriptions[I], .fallback=&ui_font_10 }
FONT(12,0,18,5);
FONT(14,1,20,5);
FONT(18,2,24,5);
FONT(24,3,30,7);
FONT(40,4,49,11);
static const lv_font_t *fonts[]={&ui_font_12,&ui_font_14,&ui_font_18,&ui_font_24,&ui_font_40};
static uint32_t u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static bool load(unsigned slot, const char *name) {
    const void *ptr; size_t size;
    if(!aqm_resource_find(name,&ptr,&size) || size<40) return false;
    const uint8_t *b=ptr;
    uint32_t n=u32(b+8), g=u32(b+12), u=u32(b+16), pixels=u32(b+20), bytes=u32(b+24);
    uint32_t line=u32(b+28), baseline=u32(b+32), range=u32(b+36);
    if(memcmp(b,"AQMFNT1\0",8) || n==0 || n>65534 || g!=40 || u!=g+(n+1)*16 ||
       pixels%4 || pixels<u+n*2 || pixels>size || bytes!=size-pixels ||
       line!=(uint32_t)fonts[slot]->line_height || baseline!=(uint32_t)fonts[slot]->base_line ||
       range==0 || range>65535) return false;
    const uint16_t *codes=(const uint16_t *)(b+u);
    const lv_font_fmt_txt_glyph_dsc_t *glyph=(const void *)(b+g);
    for(uint32_t i=0;i<n;i++) if((i && codes[i]<=codes[i-1]) || codes[i]>=range) return false;
    for(uint32_t i=0;i<=n;i++) {
        uint32_t need=((uint32_t)glyph[i].box_w*glyph[i].box_h+7)/8;
        if(glyph[i].box_w>255 || glyph[i].box_h>255 || glyph[i].adv_w>65535 ||
           glyph[i].bitmap_index>bytes || need>bytes-glyph[i].bitmap_index) return false;
    }
    maps[slot]=(lv_font_fmt_txt_cmap_t){.range_start=32,.range_length=range,
        .glyph_id_start=1,.unicode_list=codes,.list_length=n,.type=LV_FONT_FMT_TXT_CMAP_SPARSE_TINY};
    descriptions[slot]=(lv_font_fmt_txt_dsc_t){.glyph_bitmap=b+pixels,.glyph_dsc=glyph,
        .cmaps=&maps[slot],.cmap_num=1,.bpp=1,.bitmap_format=0};
    return true;
}
bool ui_fonts_init(void) {
    static bool initialized, ready;
    if(initialized) return ready;
    initialized=true;
    for(unsigned i=0;i<5;i++) descriptions[i]=*(const lv_font_fmt_txt_dsc_t *)ui_font_10.dsc;
    if(aqm_resources_init()!=ESP_OK) return false;
    const char *names[]={"font/12","font/14","font/18","font/24","font/40"};
    for(unsigned i=0;i<5;i++) {
        if(!load(i,names[i])) {
            for(unsigned j=0;j<5;j++) descriptions[j]=*(const lv_font_fmt_txt_dsc_t *)ui_font_10.dsc;
            return false;
        }
    }
    ready=true;
    return true;
}
