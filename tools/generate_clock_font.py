"""Render native-size clock digits from the bundled DejaVu Sans Bold font.
Requires the FreeType shared library. Run from the project root.
"""
import ctypes as C
import ctypes.util
from pathlib import Path

ptr = C.c_void_p
long = C.c_long
uint = C.c_uint

class Generic(C.Structure):
    _fields_ = [("data", ptr), ("finalizer", ptr)]

class Vector(C.Structure):
    _fields_ = [("x", long), ("y", long)]

class BBox(C.Structure):
    _fields_ = [(n, long) for n in ("xMin", "yMin", "xMax", "yMax")]

class Metrics(C.Structure):
    _fields_ = [(n, long) for n in ("width", "height", "horiBearingX", "horiBearingY",
                                     "horiAdvance", "vertBearingX", "vertBearingY", "vertAdvance")]

class Bitmap(C.Structure):
    _fields_ = [("rows", uint), ("width", uint), ("pitch", C.c_int),
                ("buffer", ptr), ("num_grays", C.c_ushort),
                ("pixel_mode", C.c_ubyte), ("palette_mode", C.c_ubyte), ("palette", ptr)]

class Slot(C.Structure):
    _fields_ = [("library", ptr), ("face", ptr), ("next", ptr), ("glyph_index", uint),
                ("generic", Generic), ("metrics", Metrics), ("linearHoriAdvance", long),
                ("linearVertAdvance", long), ("advance", Vector), ("format", uint),
                ("bitmap", Bitmap), ("bitmap_left", C.c_int), ("bitmap_top", C.c_int)]

class Face(C.Structure):
    _fields_ = [(n, long) for n in ("num_faces", "face_index", "face_flags", "style_flags", "num_glyphs")] + [
        ("family_name", C.c_char_p), ("style_name", C.c_char_p),
        ("num_fixed_sizes", C.c_int), ("available_sizes", ptr),
        ("num_charmaps", C.c_int), ("charmaps", ptr), ("generic", Generic),
        ("bbox", BBox), ("units_per_EM", C.c_ushort)] + [
        (n, C.c_short) for n in ("ascender", "descender", "height", "max_advance_width",
                                  "max_advance_height", "underline_position", "underline_thickness")] + [
        ("glyph", C.POINTER(Slot))]

ft = C.CDLL(ctypes.util.find_library("freetype"))
ft.FT_Init_FreeType.argtypes = [C.POINTER(ptr)]
ft.FT_New_Face.argtypes = [ptr, C.c_char_p, long, C.POINTER(C.POINTER(Face))]
ft.FT_Set_Pixel_Sizes.argtypes = [C.POINTER(Face), uint, uint]
ft.FT_Load_Char.argtypes = [C.POINTER(Face), C.c_ulong, C.c_int]
ft.FT_Done_Face.argtypes = [C.POINTER(Face)]
ft.FT_Done_FreeType.argtypes = [ptr]

def check(code):
    if code:
        raise RuntimeError(f"FreeType error {code}")

library = ptr()
face = C.POINTER(Face)()
check(ft.FT_Init_FreeType(C.byref(library)))
check(ft.FT_New_Face(library, b"tools/fonts/DejaVuSans-Bold.ttf", 0, C.byref(face)))
# Condensed proportions match the reference cards.
check(ft.FT_Set_Pixel_Sizes(face, 300, 600))
glyphs = []
for digit in range(10):
    check(ft.FT_Load_Char(face, ord(str(digit)), 4))  # FT_LOAD_RENDER, grayscale
    slot = face.contents.glyph.contents
    bm = slot.bitmap
    if bm.pixel_mode != 2 or bm.pitch <= 0:
        raise RuntimeError("Expected grayscale bitmap with positive pitch")
    raw = C.string_at(bm.buffer, bm.pitch * bm.rows)
    samples = []
    for y in range(bm.rows):
        for x in range(bm.width):
            samples.append((raw[y * bm.pitch + x] * 15 + 127) // 255)
    glyphs.append((bm.width, bm.rows, slot.bitmap_left, slot.bitmap_top,
                   (slot.advance.x + 32) // 64, samples))
check(ft.FT_Done_Face(face))
check(ft.FT_Done_FreeType(library))
advance = max(g[4] for g in glyphs)
ascent = max(g[3] for g in glyphs)
descent = max(g[1] - g[3] for g in glyphs)
bitmap = []
metrics = []
for w, h, left, top, adv, samples in glyphs:
    metrics.append((len(bitmap), w, h, left + (advance - adv) // 2, top - h))
    if len(samples) % 2:
        samples.append(0)
    bitmap.extend((samples[i] << 4) | samples[i+1] for i in range(0, len(samples), 2))

lines = ["/* Generated from DejaVu Sans Bold by tools/generate_clock_font.py.",
         " * See tools/fonts/DejaVu-LICENSE.txt. */", '#include "lvgl.h"',
         "static const uint8_t bitmap[] = {"]
for i in range(0, len(bitmap), 24):
    lines.append("    " + ",".join(f"0x{x:02x}" for x in bitmap[i:i+24]) + ",")
lines += ["};", "static const lv_font_fmt_txt_glyph_dsc_t glyphs[] = {", "    {0},"]
for start, w, h, x, y in metrics:
    lines.append(f"    {{.bitmap_index={start}, .adv_w={advance*16}, .box_w={w}, .box_h={h}, .ofs_x={x}, .ofs_y={y}}},")
lines += ["};", "static const lv_font_fmt_txt_cmap_t cmaps[] = {",
          "    {.range_start=48, .range_length=10, .glyph_id_start=1, .type=LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},",
          "};", "static lv_font_fmt_txt_glyph_cache_t cache;",
          "static const lv_font_fmt_txt_dsc_t descriptor = {",
          "    .glyph_bitmap=bitmap, .glyph_dsc=glyphs, .cmaps=cmaps,",
          "    .cmap_num=1, .bpp=4, .bitmap_format=0, .cache=&cache", "};",
          "const lv_font_t clock_digits_font = {",
          "    .get_glyph_dsc=lv_font_get_glyph_dsc_fmt_txt,",
          "    .get_glyph_bitmap=lv_font_get_bitmap_fmt_txt,",
          f"    .line_height={ascent+descent}, .base_line={descent}, .subpx=LV_FONT_SUBPX_NONE,",
          "    .dsc=&descriptor", "};", ""]
Path("main/APP/clock_digits_font.c").write_text("\n".join(lines))
