#!/usr/bin/env python3
"""Packs a flint program into a .fli app.

usage: mkfli.py app.txt program-or-main.js out.fli [icon.png]

app.txt has one "key = value" per line: name, title, version, author and about.
"""
import hashlib
import io
import re
import struct
import sys
import tarfile

MAX_SIZE = 8 << 20
SCRIPT_SIZE = 1 << 20
LIMITS = {"name": 24, "title": 31, "version": 15, "author": 31, "about": 79}


def fail(message):
    sys.exit(f"mkfli: {message}")


def read_manifest(path):
    values = {}
    with open(path, encoding="utf-8") as source:
        for number, line in enumerate(source, 1):
            line = line.strip()
            if not line:
                continue
            key, equals, value = (part.strip() for part in line.partition("="))
            if not equals or key not in LIMITS:
                fail(f"{path}:{number}: expected one of {', '.join(LIMITS)}")
            if key in values:
                fail(f"{path}:{number}: {key} is there twice")
            if len(value.encode()) > LIMITS[key]:
                fail(f"{key} is too long, the limit is {LIMITS[key]} bytes")
            if any(ord(c) < 32 or ord(c) == 127 for c in value):
                fail(f"{key} has a control character in it")
            values[key] = value
    for key in LIMITS:
        if key != "about" and not values.get(key):
            fail(f"{path} needs a {key}")
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]*", values["name"]):
        fail("name can only use a-z, 0-9 and -")
    return values


def main():
    if len(sys.argv) not in (4, 5):
        sys.exit(__doc__.strip())
    values = read_manifest(sys.argv[1])
    with open(sys.argv[2], "rb") as source:
        program = source.read()
    script = sys.argv[2].endswith(".js")
    if script:
        if not program or len(program) > SCRIPT_SIZE or b"\0" in program:
            fail(f"{sys.argv[2]} is empty, larger than 1 MB or not text")
    elif len(program) < 64 or program[:5] != b"\x7fELF\x02" or struct.unpack_from("<HH", program, 16) != (2, 0x3E):
        fail(f"{sys.argv[2]} is not a flint program")
    icon = b""
    if len(sys.argv) == 5:
        with open(sys.argv[4], "rb") as source:
            icon = source.read()
        if not icon.startswith(b"\x89PNG\r\n\x1a\n"):
            fail("the icon has to be a PNG")
    lines = ["format = 1"] + [f"{key} = {values[key]}" for key in LIMITS if values.get(key)]
    lines.append(f"sha256 = {hashlib.sha256(program + icon).hexdigest()}")
    files = [("app.txt", ("\n".join(lines) + "\n").encode()), ("main.js" if script else "program", program)]
    if icon:
        files.append(("icon.png", icon))
    archive = io.BytesIO()
    with tarfile.open(fileobj=archive, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in files:
            entry = tarfile.TarInfo(name)
            entry.size = len(data)
            tar.addfile(entry, io.BytesIO(data))
    if len(archive.getvalue()) > MAX_SIZE:
        fail("the app is larger than 8 MB, flint would not load it")
    with open(sys.argv[3], "wb") as out:
        out.write(archive.getvalue())


main()
