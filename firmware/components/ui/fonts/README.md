# ManaPool UI font family

The checked-in 10/12/14/18/24/40 px fonts are 1-bpp subsets of Adobe Source Han Sans SC, distributed under [SIL OFL 1.1](OFL.txt). Font 10 contains printable ASCII only for compact badges; card v3 rejects Chinese-capable bindings at that size. Sizes 12/14/18/24/40 include ASCII, the complete GB2312 repertoire (including 6,763 common Han characters), and UI symbols including ¥, £ and €. Account names and Chinese remarks use the same coverage in native desktop previews and firmware.

UTF8 storage preserves arbitrary Unicode, but characters outside this repertoire (including most emoji and uncommon Han characters) require an added glyph before they can render. Chinese-capable sizes have 7,544 glyphs each. Firmware builds must check the final binary against the 4 MiB application partition.

Line height / baseline pairs are 10: 12/3, 12: 18/5, 14: 20/5, 18: 24/5, 24: 30/7 and 40: 49/11. The generator uses FreeType monochrome hinted masks and their actual bitmap offsets, without thresholding antialiased images, and checks every glyph against these boxes to prevent clipping.

`LV_FONT_FMT_TXT_LARGE=1` is required for the 40 px font because its bitmap exceeds the default 20-bit glyph offset range. Firmware configuration and both native preview configurations enable it consistently.

Source: [SourceHanSansSC-Normal.otf](https://raw.githubusercontent.com/adobe-fonts/source-han-sans/release/OTF/SimplifiedChinese/SourceHanSansSC-Normal.otf)

SHA256: 7e5b7e586262f5e187c3397935b3a0dfbe28e08a916be0f60ec7fee2b50abd6d

Run from firmware with Python/Pillow after changing text:

~~~powershell
foreach ($spec in @(@(12,18,5),@(14,20,5),@(18,24,5),@(24,30,7),@(40,49,11))) {
    $size = $spec[0]
    $fontArgs = @('tools/generate_ui_font.py', '--font', 'PATH/SourceHanSansSC-Normal.otf',
      '--source', 'components/ui/aqm_ui.c', '--source', 'components/ui/ui.c',
      '--source', 'components/network/network.c',
      '--source', 'components/card_layout/card_layout.c',
      '--source', 'tests/ui_preview/preview.c', '--size', $size.ToString(),
      '--symbol', ('ui_font_' + $size), '--output', ('components/ui/ui_font_' + $size + '.c'))
    $fontArgs += @('--gb2312','--line-height',$spec[1].ToString(),'--baseline',$spec[2].ToString())
    python @fontArgs
    if ($LASTEXITCODE -ne 0) { throw 'Font generation failed' }
}
python tools/generate_ui_font.py --font PATH/SourceHanSansSC-Normal.otf --size 10 --symbol ui_font_10 --output components/ui/ui_font_10.c --ascii-only --line-height 12 --baseline 3
~~~

The generator validates the source hash and detects missing non-ASCII glyphs. Regular firmware builds use generated C files, require no font download and contain no host preview data.
