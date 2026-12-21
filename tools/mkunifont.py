import sys

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

PATH = "/usr/share/fonts/opentype/unifont/unifont.otf"


def main(out_path):
    font = ImageFont.truetype(PATH, 16)
    cmap = TTFont(PATH).getBestCmap()
    codes = []
    wide = []
    bits = bytearray()
    for code in range(0x100, 0x10000):
        if code not in cmap or 0xd800 <= code <= 0xf8ff:
            continue
        char = chr(code)
        width = 16 if font.getlength(char) > 8 else 8
        image = Image.new("1", (16, 16), 0)
        ImageDraw.Draw(image).text((0, 14), char, font=font, anchor="ls", fill=1)
        rows = bytearray()
        for y in range(16):
            value = 0
            for x in range(16):
                if image.getpixel((x, y)):
                    value |= 1 << (15 - x)
            rows += bytes([value >> 8, value & 255])
        if not any(rows):
            continue
        codes.append(code)
        wide.append(width == 16)
        bits += rows
    flags = bytearray((len(wide) + 7) // 8)
    for i, w in enumerate(wide):
        if w:
            flags[i // 8] |= 1 << (i % 8)
    with open(out_path, "w") as out:
        out.write("#include <stdint.h>\n")
        out.write("const uint32_t unifont_count = %d;\n" % len(codes))
        out.write("const uint16_t unifont_codes[] = {%s};\n" % ",".join(str(c) for c in codes))
        out.write("const uint8_t unifont_wide[] = {%s};\n" % ",".join(str(b) for b in flags))
        out.write("const uint8_t unifont_bits[] = {%s};\n" % ",".join(str(b) for b in bits))


main(sys.argv[1])
