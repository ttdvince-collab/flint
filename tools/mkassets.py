import gzip
import sys

from PIL import Image, ImageDraw, ImageFilter

LOGO_SIZES = {"flint_logo_large": 256, "flint_logo_medium": 128, "flint_logo_small": 24}
ASCII_COLUMNS = 34
ASCII_ROWS = 17
ASCII_RAMP = " .:-=+*#%@"


def load_psf(path):
    data = gzip.open(path).read() if path.endswith(".gz") else open(path, "rb").read()
    if data[:4] == b"\x72\xb5\x4a\x86":
        header_size = int.from_bytes(data[8:12], "little")
        flags = int.from_bytes(data[12:16], "little")
        count = int.from_bytes(data[16:20], "little")
        glyph_size = int.from_bytes(data[20:24], "little")
        height = int.from_bytes(data[24:28], "little")
        width = int.from_bytes(data[28:32], "little")
        glyphs = [data[header_size + i * glyph_size:header_size + (i + 1) * glyph_size] for i in range(count)]
        mapping = {}
        if flags & 1:
            table = data[header_size + count * glyph_size:]
            index = 0
            for entry in table.split(b"\xff")[:count]:
                single = entry.split(b"\xfe")[0]
                for char in single.decode("utf-8", "ignore"):
                    mapping.setdefault(ord(char), index)
                index += 1
        else:
            mapping = {i: i for i in range(count)}
    elif data[:2] == b"\x36\x04":
        mode, glyph_size = data[2], data[3]
        count = 512 if mode & 1 else 256
        width, height = 8, glyph_size
        glyphs = [data[4 + i * glyph_size:4 + (i + 1) * glyph_size] for i in range(count)]
        mapping = {}
        if mode & 2:
            table = data[4 + count * glyph_size:]
            index = 0
            position = 0
            while index < count and position + 1 < len(table):
                value = int.from_bytes(table[position:position + 2], "little")
                position += 2
                if value == 0xFFFF:
                    index += 1
                elif value != 0xFFFE:
                    mapping.setdefault(value, index)
        else:
            mapping = {i: i for i in range(count)}
    else:
        sys.exit("unsupported font format")
    if width != 8 or height != 16:
        sys.exit("font must be 8x16")
    return [glyphs[mapping.get(code, mapping.get(ord("?"), 0))] for code in range(128)]


def logo_layers(path):
    source = Image.open(path).convert("L")
    binary = source.point(lambda value: 255 if value > 128 else 0)
    ImageDraw.floodfill(binary, (0, 0), 128)
    alpha = binary.point(lambda value: 0 if value == 128 else 255)
    bbox = alpha.getbbox()
    side = max(bbox[2] - bbox[0], bbox[3] - bbox[1])
    center_x = (bbox[0] + bbox[2]) // 2
    center_y = (bbox[1] + bbox[3]) // 2
    box = (center_x - side // 2, center_y - side // 2, center_x + side // 2, center_y + side // 2)
    return source.crop(box), alpha.crop(box)


def scale_lines(luminance, size):
    work = luminance.resize((size * 4, size * 4), Image.BOX)
    work = work.filter(ImageFilter.MinFilter(3)).filter(ImageFilter.MinFilter(3))
    return work.resize((size, size), Image.LANCZOS)


def ascii_art(luminance, alpha):
    cell_w = luminance.width / ASCII_COLUMNS
    cell_h = luminance.height / ASCII_ROWS
    lines = []
    for row in range(ASCII_ROWS):
        line = ""
        for column in range(ASCII_COLUMNS):
            box = (int(column * cell_w), int(row * cell_h), int((column + 1) * cell_w), int((row + 1) * cell_h))
            ink = 255 - luminance.crop(box).resize((1, 1), Image.BOX).getpixel((0, 0))
            darkest = 255 - min(luminance.crop(box).getdata())
            coverage = max(ink * 3, darkest // 3)
            line += ASCII_RAMP[min(len(ASCII_RAMP) - 1, coverage * len(ASCII_RAMP) // 256)]
        lines.append(line.rstrip())
    return lines


def color_image(path, size):
    image = Image.open(path).convert("RGBA")
    image = image.crop(image.getbbox()).convert("RGBa")
    scale = size / max(image.size)
    image = image.resize((max(1, round(image.width * scale)), max(1, round(image.height * scale))), Image.LANCZOS)
    return image.convert("RGBA")


def c_bytes(values):
    values = list(values)
    return ",\n".join(", ".join(str(v) for v in values[i:i + 24]) for i in range(0, len(values), 24))


def main():
    font_path, logo_path, company_path, panic_path, output_path = sys.argv[1:6]
    glyphs = load_psf(font_path)
    luminance, alpha = logo_layers(logo_path)
    out = ['#include <flint/assets.h>', ""]
    out.append("const unsigned char flint_font[128][16] = {")
    out.append(",\n".join("{" + ", ".join(str(b) for b in glyph) + "}" for glyph in glyphs))
    out.append("};")
    for name, size in LOGO_SIZES.items():
        small_lum = scale_lines(luminance, size)
        small_alpha = alpha.resize((size, size), Image.LANCZOS)
        pixels = []
        for a, l in zip(small_alpha.getdata(), small_lum.getdata()):
            pixels.extend((a, l))
        out.append(f"static const unsigned char {name}_pixels[] = {{\n{c_bytes(pixels)}\n}};")
        out.append(f"const struct flint_image {name} = {{ {size}, {size}, {name}_pixels }};")
    mark = color_image(company_path, 36)
    out.append(f"static const unsigned char vinbid_mark_pixels[] = {{\n{c_bytes(mark.tobytes())}\n}};")
    out.append(f"const struct flint_color_image vinbid_mark = {{ {mark.width}, {mark.height}, vinbid_mark_pixels }};")
    cat = color_image(panic_path, 112)
    out.append(f"static const unsigned char panic_cat_pixels[] = {{\n{c_bytes(cat.tobytes())}\n}};")
    out.append(f"const struct flint_color_image panic_cat = {{ {cat.width}, {cat.height}, panic_cat_pixels }};")
    lines = ascii_art(luminance, alpha)
    out.append("const char *const flint_logo_ascii[] = {")
    out.append(",\n".join('"' + line.replace("\\", "\\\\").replace('"', '\\"') + '"' for line in lines) + ",\n0")
    out.append("};")
    with open(output_path, "w") as handle:
        handle.write("\n".join(out) + "\n")


main()
