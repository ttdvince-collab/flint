import math
import sys

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFilter, ImageFont

INTER = "/usr/share/fonts/opentype/inter/"
MONO = "/usr/share/fonts/truetype/jetbrains-mono/"

FACES = [
    ("face_ui", INTER + "Inter-Regular.otf", 14),
    ("face_ui_bold", INTER + "Inter-SemiBold.otf", 14),
    ("face_small", INTER + "Inter-Regular.otf", 12),
    ("face_title", INTER + "Inter-SemiBold.otf", 13),
    ("face_h1", INTER + "InterDisplay-Bold.otf", 28),
    ("face_h2", INTER + "InterDisplay-SemiBold.otf", 21),
    ("face_h3", INTER + "Inter-SemiBold.otf", 17),
    ("face_large", INTER + "InterDisplay-SemiBold.otf", 24),
    ("face_text17", INTER + "Inter-Regular.otf", 17),
    ("face_text21", INTER + "Inter-Regular.otf", 21),
    ("face_mono", MONO + "JetBrainsMono-Regular.ttf", 13),
    ("face_mono_bold", MONO + "JetBrainsMono-Bold.ttf", 13),
]

RANGES = [
    (0x20, 0x7E), (0xA0, 0x17F), (0x370, 0x3FF), (0x400, 0x4FF), (0x2010, 0x2027), (0x2030, 0x203A),
    (0x20AC, 0x20AC), (0x2122, 0x2122), (0x2190, 0x2195), (0x2212, 0x2212), (0x25B2, 0x25CF),
    (0x25E6, 0x25E6), (0x2713, 0x2713), (0xFFFD, 0xFFFD),
]

SCALE = 4


def c_bytes(values):
    values = bytes(values)
    rows = []
    for i in range(0, len(values), 32):
        rows.append(",".join(str(v) for v in values[i:i + 32]))
    return ",\n".join(rows)


def emit_face(out, name, path, size):
    font = ImageFont.truetype(path, size)
    cmap = TTFont(path).getBestCmap()
    ascent, descent = font.getmetrics()
    glyphs = []
    alpha = bytearray()
    for first, last in RANGES:
        for code in range(first, last + 1):
            if code not in cmap:
                continue
            char = chr(code)
            advance = round(font.getlength(char) * 64)
            mask, (left, top) = font.getmask2(char, mode="L", anchor="ls")
            width, height = mask.size
            data = bytes(min(255, round(255 * (value / 255) ** 0.8)) for value in mask)
            glyphs.append((code, left, top, width, height, advance, len(alpha)))
            alpha.extend(data)
    out.append(f"static const unsigned char {name}_alpha[] = {{\n{c_bytes(alpha)}\n}};")
    out.append(f"static const struct glyph {name}_glyphs[] = {{")
    out.append(",\n".join("{%d,%d,%d,%d,%d,%d,%d}" % g for g in glyphs))
    out.append("};")
    out.append(f"const struct typeface {name} = {{ {size}, {ascent}, {descent}, {len(glyphs)}, "
               f"{name}_glyphs, {name}_alpha }};")


def canvas(size):
    return Image.new("RGBA", (size * SCALE, size * SCALE), (0, 0, 0, 0))


def finish(image, size):
    return image.resize((size, size), Image.LANCZOS)


def stroke_icon(size, draw_fn):
    image = Image.new("L", (size * SCALE, size * SCALE), 0)
    draw_fn(ImageDraw.Draw(image), size * SCALE)
    return image.resize((size, size), Image.LANCZOS)


def chevron(left):
    def draw(d, s):
        w = s * 0.11
        x0, x1 = (s * 0.62, s * 0.36) if left else (s * 0.38, s * 0.64)
        d.line([(x0, s * 0.2), (x1, s * 0.5), (x0, s * 0.8)], fill=255, width=round(w), joint="curve")
        for x, y in ((x0, s * 0.2), (x1, s * 0.5), (x0, s * 0.8)):
            d.ellipse([x - w / 2, y - w / 2, x + w / 2, y + w / 2], fill=255)
    return draw


def reload_icon(d, s):
    w = round(s * 0.1)
    box = [s * 0.2, s * 0.2, s * 0.8, s * 0.8]
    d.arc(box, start=-60, end=250, fill=255, width=w)
    cx, cy, r = s * 0.5, s * 0.5, s * 0.3
    angle = math.radians(-60)
    tip_x, tip_y = cx + r * math.cos(angle), cy + r * math.sin(angle)
    d.polygon([(tip_x + s * 0.13, tip_y - s * 0.02), (tip_x - s * 0.07, tip_y - s * 0.13),
               (tip_x - s * 0.02, tip_y + s * 0.12)], fill=255)


def home_icon(d, s):
    w = round(s * 0.09)
    d.line([(s * 0.14, s * 0.5), (s * 0.5, s * 0.16), (s * 0.86, s * 0.5)], fill=255, width=w, joint="curve")
    d.line([(s * 0.26, s * 0.42), (s * 0.26, s * 0.84), (s * 0.74, s * 0.84), (s * 0.74, s * 0.42)], fill=255,
           width=w, joint="curve")
    d.rectangle([s * 0.43, s * 0.6, s * 0.57, s * 0.84], fill=255)


def lock_icon(d, s):
    w = round(s * 0.12)
    d.arc([s * 0.28, s * 0.1, s * 0.72, s * 0.6], start=180, end=360, fill=255, width=w)
    d.line([(s * 0.28 + w / 2, s * 0.35), (s * 0.28 + w / 2, s * 0.48)], fill=255, width=w)
    d.line([(s * 0.72 - w / 2, s * 0.35), (s * 0.72 - w / 2, s * 0.48)], fill=255, width=w)
    d.rounded_rectangle([s * 0.16, s * 0.44, s * 0.84, s * 0.92], radius=s * 0.1, fill=255)


def plus_icon(d, s):
    w = round(s * 0.1)
    d.line([(s * 0.5, s * 0.2), (s * 0.5, s * 0.8)], fill=255, width=w)
    d.line([(s * 0.2, s * 0.5), (s * 0.8, s * 0.5)], fill=255, width=w)


def gradient_square(size, top, bottom, radius=0.23):
    s = size * SCALE
    fill = Image.new("RGBA", (s, s))
    for y in range(s):
        t = y / (s - 1)
        color = tuple(round(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,)
        ImageDraw.Draw(fill).line([(0, y), (s, y)], fill=color)
    mask = Image.new("L", (s, s), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, s - 1, s - 1], radius=s * radius, fill=255)
    image = canvas(size)
    image.paste(fill, (0, 0), mask)
    return image


def with_shadow(image, size, pad):
    total = size + pad * 2
    s = total * SCALE
    base = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    alpha = image.split()[3]
    shadow = Image.new("RGBA", image.size, (0, 0, 0, 90))
    shadow.putalpha(alpha.point(lambda a: a * 90 // 255))
    base.paste(shadow, (pad * SCALE, pad * SCALE + SCALE * 2), shadow)
    base = base.filter(ImageFilter.GaussianBlur(SCALE * 2))
    base.alpha_composite(image, (pad * SCALE, pad * SCALE))
    return base.resize((total, total), Image.LANCZOS)


def app_browser(size):
    image = gradient_square(size, (96, 165, 250), (29, 78, 216))
    d = ImageDraw.Draw(image)
    s = size * SCALE
    w = round(s * 0.045)
    c = s / 2
    r = s * 0.3
    d.ellipse([c - r, c - r, c + r, c + r], outline=(255, 255, 255, 255), width=w)
    d.ellipse([c - r * 0.45, c - r, c + r * 0.45, c + r], outline=(255, 255, 255, 255), width=w)
    d.line([(c - r, c), (c + r, c)], fill=(255, 255, 255, 255), width=w)
    d.line([(c, c - r), (c, c + r)], fill=(255, 255, 255, 255), width=w)
    for y in (c - r * 0.5, c + r * 0.5):
        half = math.sqrt(r * r - (y - c) ** 2)
        d.line([(c - half, y), (c + half, y)], fill=(255, 255, 255, 255), width=w)
    return image


def app_terminal(size):
    image = gradient_square(size, (75, 85, 99), (17, 24, 39))
    d = ImageDraw.Draw(image)
    s = size * SCALE
    w = round(s * 0.07)
    green = (134, 239, 172, 255)
    d.line([(s * 0.24, s * 0.32), (s * 0.42, s * 0.47), (s * 0.24, s * 0.62)], fill=green, width=w, joint="curve")
    d.line([(s * 0.48, s * 0.66), (s * 0.74, s * 0.66)], fill=green, width=w)
    return image


def app_files(size):
    image = gradient_square(size, (224, 242, 254), (186, 230, 253))
    d = ImageDraw.Draw(image)
    s = size * SCALE
    d.rounded_rectangle([s * 0.16, s * 0.26, s * 0.5, s * 0.42], radius=s * 0.05, fill=(37, 99, 235, 255))
    d.rounded_rectangle([s * 0.16, s * 0.32, s * 0.84, s * 0.76], radius=s * 0.06, fill=(59, 130, 246, 255))
    d.rounded_rectangle([s * 0.16, s * 0.4, s * 0.84, s * 0.76], radius=s * 0.06, fill=(96, 165, 250, 255))
    return image


def app_about(size, logo_path):
    image = gradient_square(size, (255, 255, 255), (229, 231, 235))
    s = size * SCALE
    logo = Image.open(logo_path).convert("L")
    bbox = Image.eval(logo, lambda v: 255 - v).getbbox()
    logo = logo.crop(bbox)
    side = round(s * 0.72)
    logo = logo.resize((side, round(side * logo.height / logo.width)), Image.LANCZOS)
    ink = Image.new("RGBA", logo.size, (17, 17, 17, 255))
    ink.putalpha(Image.eval(logo, lambda v: 255 - v))
    image.alpha_composite(ink, ((s - logo.width) // 2, (s - logo.height) // 2))
    return image


def company_mark(path, size):
    image = Image.open(path).convert("RGBA")
    image = image.crop(image.getbbox()).convert("RGBa")
    scale = size / max(image.size)
    image = image.resize((max(1, round(image.width * scale)), max(1, round(image.height * scale))), Image.LANCZOS)
    return image.convert("RGBA")


def app_settings(size):
    image = gradient_square(size, (209, 213, 219), (107, 114, 128))
    d = ImageDraw.Draw(image)
    s = size * SCALE
    c = s / 2
    outer = s * 0.33
    tooth = s * 0.09
    for i in range(8):
        angle = math.radians(i * 45)
        x = c + math.cos(angle) * outer
        y = c + math.sin(angle) * outer
        d.ellipse([x - tooth, y - tooth, x + tooth, y + tooth], fill=(243, 244, 246, 255))
    r = s * 0.3
    d.ellipse([c - r, c - r, c + r, c + r], fill=(243, 244, 246, 255))
    r = s * 0.12
    d.ellipse([c - r, c - r, c + r, c + r], fill=(107, 114, 128, 255))
    return image


def file_icon(size):
    image = canvas(size)
    d = ImageDraw.Draw(image)
    s = size * SCALE
    fold = s * 0.28
    outline = (156, 163, 175, 255)
    d.polygon([(s * 0.2, s * 0.08), (s * 0.8 - fold, s * 0.08), (s * 0.8, s * 0.08 + fold), (s * 0.8, s * 0.92),
               (s * 0.2, s * 0.92)], fill=(255, 255, 255, 255), outline=outline, width=SCALE)
    d.line([(s * 0.8 - fold, s * 0.08), (s * 0.8 - fold, s * 0.08 + fold), (s * 0.8, s * 0.08 + fold)],
           fill=outline, width=SCALE)
    for y in (0.5, 0.62, 0.74):
        d.line([(s * 0.3, s * y), (s * 0.7, s * y)], fill=(209, 213, 219, 255), width=SCALE)
    return image


def program_icon(size):
    image = gradient_square(size, (167, 139, 250), (109, 40, 217), 0.25)
    d = ImageDraw.Draw(image)
    s = size * SCALE
    d.polygon([(s * 0.5, s * 0.2), (s * 0.8, s * 0.5), (s * 0.5, s * 0.8), (s * 0.2, s * 0.5)],
              fill=(255, 255, 255, 230))
    return image


def cursor_image():
    w, h = 18, 26
    s = SCALE
    image = Image.new("RGBA", (w * s, h * s), (0, 0, 0, 0))
    d = ImageDraw.Draw(image)
    points = [(2, 2), (2, 19.5), (6.2, 15.6), (9.2, 22.4), (12, 21.2), (9.1, 14.6), (14.6, 14.4)]
    scaled = [(x * s, y * s) for x, y in points]
    shadow = Image.new("RGBA", image.size, (0, 0, 0, 0))
    ImageDraw.Draw(shadow).polygon([(x + s, y + s * 1.5) for x, y in scaled], fill=(0, 0, 0, 110))
    shadow = shadow.filter(ImageFilter.GaussianBlur(s))
    image.alpha_composite(shadow)
    d.polygon(scaled, fill=(255, 255, 255, 255))
    inner = [(2.9, 4.4), (2.9, 17.4), (6.5, 14.1), (9.6, 21.1), (11, 20.5), (7.9, 13.5), (12.4, 13.4)]
    d.polygon([(x * s, y * s) for x, y in inner], fill=(17, 17, 17, 255))
    return image.resize((w, h), Image.LANCZOS)


def emit_icon(out, name, image):
    if image.mode == "L":
        data, channels = image.tobytes(), 1
    else:
        data, channels = image.convert("RGBA").tobytes(), 4
    out.append(f"static const unsigned char {name}_pixels[] = {{\n{c_bytes(data)}\n}};")
    out.append(f"const struct icon {name} = {{ {image.width}, {image.height}, {channels}, {name}_pixels }};")


def main():
    logo_path, company_path, output_path = sys.argv[1:4]
    out = ['#include "ui.h"', ""]
    for name, path, size in FACES:
        emit_face(out, name, path, size)
    emit_icon(out, "icon_back", stroke_icon(18, chevron(True)))
    emit_icon(out, "icon_forward", stroke_icon(18, chevron(False)))
    emit_icon(out, "icon_reload", stroke_icon(16, reload_icon))
    emit_icon(out, "icon_home", stroke_icon(17, home_icon))
    emit_icon(out, "icon_lock", stroke_icon(11, lock_icon))
    emit_icon(out, "icon_plus", stroke_icon(14, plus_icon))
    dock = 54
    emit_icon(out, "app_browser", with_shadow(app_browser(dock), dock, 6))
    emit_icon(out, "app_terminal", with_shadow(app_terminal(dock), dock, 6))
    emit_icon(out, "app_files", with_shadow(app_files(dock), dock, 6))
    emit_icon(out, "app_about", with_shadow(app_about(dock, logo_path), dock, 6))
    emit_icon(out, "app_about_large", finish(app_about(96, logo_path), 96))
    emit_icon(out, "icon_file", finish(file_icon(20), 20))
    emit_icon(out, "icon_program", finish(program_icon(20), 20))
    emit_icon(out, "icon_menu_logo", finish(app_about(18, logo_path), 18))
    emit_icon(out, "cursor_arrow", cursor_image())
    emit_icon(out, "vinbid_small", company_mark(company_path, 22))
    emit_icon(out, "vinbid_large", company_mark(company_path, 40))
    emit_icon(out, "app_settings", with_shadow(app_settings(dock), dock, 6))
    emit_icon(out, "icon_settings_small", finish(app_settings(18), 18))
    with open(output_path, "w") as handle:
        handle.write("\n".join(out) + "\n")


main()
