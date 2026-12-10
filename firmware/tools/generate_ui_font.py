"""Generate a 1-bpp LVGL subset from Adobe Source Han Sans (SIL OFL 1.1)."""
import argparse
import hashlib
from pathlib import Path
from PIL import ImageFont

FONT_SHA256 = "7e5b7e586262f5e187c3397935b3a0dfbe28e08a916be0f60ec7fee2b50abd6d"

def generate(font_path, sources, size=18, symbol="ui_font_18", ascii_only=False, gb2312=False, line_height=None, baseline=None):
    if hashlib.sha256(font_path.read_bytes()).hexdigest() != FONT_SHA256:
        raise ValueError("Unexpected source font revision")
    chars = set(map(chr, range(32,127)))
    if gb2312:
        for high in range(0xA1,0xF8):
            for low in range(0xA1,0xFF):
                try:
                    chars.add(bytes((high,low)).decode("gb2312"))
                except UnicodeDecodeError:
                    pass
    for source in ([] if ascii_only else sources):
        chars.update(ch for ch in source.read_text(encoding="utf-8") if ord(ch)>=160)
    codes = sorted(map(ord,chars))
    font=ImageFont.truetype(str(font_path),size)
    # FreeType monochrome hinting preserves narrow strokes at small sizes.
    # Use its actual mask box and offsets, not an antialiased bounding box.
    masks=[font.getmask2(chr(cp),mode="1",anchor="ls") for cp in codes]
    bounds=[(offset[0],offset[1],offset[0]+mask.size[0],offset[1]+mask.size[1]) for mask,offset in masks]
    min_top=min(b[1] for b in bounds)
    max_bottom=max(b[3] for b in bounds)
    line_height=size+6 if line_height is None else line_height
    baseline=5 if baseline is None else baseline
    if line_height-baseline < -min_top or baseline < max_bottom:
        raise ValueError(f"Font line box clips glyphs: top={min_top}, bottom={max_bottom}, line_height={line_height}, baseline={baseline}")
    missing_mask=font.getmask(chr(0x10ffff))
    missing_signature=(missing_mask.size,bytes(missing_mask))
    for cp in codes:
        if cp>=160:
            mask=font.getmask(chr(cp))
            if (mask.size,bytes(mask))==missing_signature:
                raise ValueError(f"Missing glyph U+{cp:04X}")
    bitmap=[]; glyphs=["{0}"]
    for code,(mask,(left,top)) in zip(codes,masks):
        ch=chr(code)
        w,h=mask.size
        bottom=top+h
        offset=len(bitmap)
        if w and h:
            bits=[int(v!=0) for v in mask]
            bits.extend([0]*((-len(bits))%8))
            for n in range(0,len(bits),8):
                bitmap.append(sum(bits[n+i]<<(7-i) for i in range(8)))
        glyphs.append("{.bitmap_index=%d,.adv_w=%d,.box_w=%d,.box_h=%d,.ofs_x=%d,.ofs_y=%d}" %
            (offset,round(font.getlength(ch)*16),w,h,left,-bottom))
    data=",\n".join(",".join(f"0x{b:02x}" for b in bitmap[n:n+24]) for n in range(0,len(bitmap),24))
    descriptors=",\n".join(glyphs)
    print(f"{symbol}: {len(codes)} glyphs, {len(bitmap)} bitmap bytes, estimated {len(bitmap)+len(glyphs)*16+len(codes)*2} compiled data bytes (LV_FONT_FMT_TXT_LARGE=1)")
    unicodes=",".join(str(cp-32) for cp in codes)
    return f"""/* Generated AQM UI font subset; SIL OFL 1.1. See fonts/OFL.txt.
 * Adobe Source Han Sans SC; source SHA256: {FONT_SHA256}
 * FreeType monochrome hinted masks, without antialias thresholding.
 * Regenerate using tools/generate_ui_font.py after adding UI text.
 */
#include "lvgl.h"
static const uint8_t bitmap[]={{ {data} }};
static const lv_font_fmt_txt_glyph_dsc_t glyphs[]={{ {descriptors} }};
static const uint16_t unicode_list[]={{ {unicodes} }};
static const lv_font_fmt_txt_cmap_t cmaps[]={{
    {{.range_start=32,.range_length={codes[-1]-31},.glyph_id_start=1,
      .unicode_list=unicode_list,.glyph_id_ofs_list=NULL,.list_length={len(codes)},
      .type=LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}}
}};
static const lv_font_fmt_txt_dsc_t font_dsc={{
    .glyph_bitmap=bitmap,.glyph_dsc=glyphs,.cmaps=cmaps,
    .kern_dsc=NULL,.kern_scale=0,.cmap_num=1,.bpp=1,.kern_classes=0,.bitmap_format=0
}};
const lv_font_t {symbol}={{
    .get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt,.get_glyph_bitmap=lv_font_get_bitmap_fmt_txt,
    .line_height={line_height},.base_line={baseline},.subpx=LV_FONT_SUBPX_NONE,
    .underline_position=-2,.underline_thickness=1,.dsc=&font_dsc
}};
"""

if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("--font",type=Path,required=True)
    p.add_argument("--source",type=Path,action="append",default=[])
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--size",type=int,default=18)
    p.add_argument("--symbol",default="ui_font_18")
    p.add_argument("--ascii-only",action="store_true")
    p.add_argument("--gb2312",action="store_true",help="Include the complete GB2312 repertoire for user account names and remarks")
    p.add_argument("--line-height",type=int)
    p.add_argument("--baseline",type=int)
    a=p.parse_args()
    a.output.write_text(generate(a.font,a.source,a.size,a.symbol,a.ascii_only,a.gb2312,a.line_height,a.baseline),encoding="utf-8",newline="\n")
