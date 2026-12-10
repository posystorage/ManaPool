#include "lvgl.h"
#include "ui_fonts.h"
#include "aqm_resources.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
LV_FONT_DECLARE(ui_font_12); LV_FONT_DECLARE(ui_font_14); LV_FONT_DECLARE(ui_font_18);
LV_FONT_DECLARE(ui_font_24); LV_FONT_DECLARE(ui_font_40);
LV_FONT_DECLARE(original_font_12); LV_FONT_DECLARE(original_font_14); LV_FONT_DECLARE(original_font_18);
LV_FONT_DECLARE(original_font_24); LV_FONT_DECLARE(original_font_40);
static unsigned char *image;
static size_t image_size;
static uint32_t u32(const unsigned char *p) { return p[0]|p[1]<<8|p[2]<<16|p[3]<<24; }
esp_err_t aqm_resources_init(void) { return image ? ESP_OK : -1; }
bool aqm_resources_ready(void) { return image!=NULL; }
const char *aqm_resources_hash(void) { return AQM_RESOURCE_SHA256; }
bool aqm_resource_find(const char *name,const void **ptr,size_t *size) {
    for(uint32_t i=0;i<u32(image+12);i++) {
        unsigned char *e=image+64+i*64;
        if(!strcmp(name,(char *)e)) {
            assert(u32(e+24)+u32(e+28)<=image_size);
            *ptr=image+u32(e+24); *size=u32(e+28); return true;
        }
    }
    return false;
}
int main(int argc,char **argv) {
    assert(argc==2 || argc==3);
    if(!strcmp(argv[1],"--missing")) {
        lv_init(); assert(!ui_fonts_init());
        lv_font_glyph_dsc_t dsc={0};
        assert(ui_font_14.get_glyph_dsc(&ui_font_14,&dsc,'A',0));
        assert(!ui_font_14.get_glyph_dsc(&ui_font_14,&dsc,0x4E2D,0));
        puts("PASS: missing resource image keeps internal ASCII recovery available"); return 0;
    }
    FILE *f=fopen(argv[1],"rb"); assert(f);
    fseek(f,0,SEEK_END); image_size=ftell(f); rewind(f);
    image=malloc(image_size); assert(image); assert(fread(image,1,image_size,f)==image_size); fclose(f);
    lv_init();
    if(argc==3) {
        /* Corrupt the first font's count; application resource hashes are tested separately. */
        assert(!strcmp(argv[2],"--invalid-font"));
        memset(image+u32(image+64+24)+8,0,4);
        assert(!ui_fonts_init());
        lv_font_glyph_dsc_t dsc={0};
        assert(ui_font_40.get_glyph_dsc(&ui_font_40,&dsc,'A',0));
        puts("PASS: malformed font metadata falls back to internal ASCII"); free(image); return 0;
    }
    assert(ui_fonts_init());
    const lv_font_t *original[]={&original_font_12,&original_font_14,&original_font_18,&original_font_24,&original_font_40};
    const lv_font_t *loaded[]={&ui_font_12,&ui_font_14,&ui_font_18,&ui_font_24,&ui_font_40};
    unsigned total=0;
    for(unsigned slot=0;slot<5;slot++) {
        unsigned glyphs=0;
        assert(original[slot]->line_height==loaded[slot]->line_height);
        assert(original[slot]->base_line==loaded[slot]->base_line);
        for(unsigned cp=0;cp<=65535;cp++) {
            lv_font_glyph_dsc_t a={0},b={0};
            bool found=original[slot]->get_glyph_dsc(original[slot],&a,cp,0);
            assert(found==loaded[slot]->get_glyph_dsc(loaded[slot],&b,cp,0));
            if(!found) continue;
            assert(a.adv_w==b.adv_w && a.box_w==b.box_w && a.box_h==b.box_h);
            assert(a.ofs_x==b.ofs_x && a.ofs_y==b.ofs_y && a.format==b.format && a.stride==b.stride);
            a.resolved_font=original[slot]; b.resolved_font=loaded[slot]; a.req_raw_bitmap=b.req_raw_bitmap=1;
            size_t bytes=(a.box_w*a.box_h+7)/8;
            if(bytes) assert(!memcmp(original[slot]->get_glyph_bitmap(&a,NULL),loaded[slot]->get_glyph_bitmap(&b,NULL),bytes));
            glyphs++;
        }
        printf("font %u: %u glyphs; all metrics and bitmap bytes identical\n",slot,glyphs);
        total+=glyphs;
    }
    printf("PASS: %u resolved glyphs, five sizes, full BMP lookup coverage\n",total);
    free(image); return 0;
}
