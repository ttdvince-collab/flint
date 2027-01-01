#!/bin/sh
set -e
cd "$(dirname "$0")/.."
[ -f bearssl/inc/bearssl.h ] || make bearssl/inc/bearssl.h
make -s -C bearssl lib > /dev/null
out=build/tests/fli
rm -rf "$out"
mkdir -p "$out/user"
cp user/*.h user/*.c "$out/user/"
sed -e 's/register long \(r[0-9]*\) __asm__("[^"]*")/long \1/' -e 's/__asm__ volatile.*;/result = 0;/' \
    -e 's/^void puts/int puts/' -e '/^int wait(/d' user/flint.h > "$out/user/flint.h"
printf 'name = demo\ntitle = Demo App\nversion = 1.2\nauthor = tester\nabout = A test.\n' > "$out/app.txt"
printf '\211PNG\r\n\032\nnot really a picture' > "$out/icon.png"
python3 - "$out" <<'PY'
import struct, sys
program = bytearray(b"\x7fELF\x02\x01\x01" + bytes(9) + struct.pack("<HH", 2, 0x3E) + bytes(44))
program += bytes(i * 7 % 256 for i in range(3000))
open(sys.argv[1] + "/program", "wb").write(program)
PY
python3 tools/mkfli.py "$out/app.txt" "$out/program" "$out/demo.fli" "$out/icon.png"
if python3 tools/mkfli.py "$out/app.txt" "$out/app.txt" "$out/bad.fli" 2> /dev/null; then echo "FAIL mkfli packed a text file"; exit 1; fi
flags="-std=gnu17 -g -O1 -w -fno-builtin -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iinclude -Ibearssl/inc"
cc=${CC:-cc}
renames=
for name in exit open close read write unlink spawn puts; do renames="$renames -D$name=flint_$name"; done
$cc $flags $renames -Dmain=flint_main -c "$out/user/appinstall.c" -o "$out/appinstall.o"
$cc $flags -c user/fli.c -o "$out/fli.o"
sed -n '/^bool app_file/,/^void cpu_name/p' user/lib.c | sed '$d' > "$out/open_file.c"
sed -i.old -e '1i\
#include "flint.h"' "$out/open_file.c"
$cc $flags $renames -I"$out/user" -c "$out/open_file.c" -o "$out/open_file.o"
$cc $flags tests/fli.c "$out/appinstall.o" "$out/open_file.o" "$out/fli.o" common/format.c bearssl/build/libbearssl.a -o "$out/test"
"$out/test" "$out/demo.fli" "$out/program"

[ -f quickjs/quickjs.h ] || make quickjs/quickjs.h
engine=build/tests/quickjs.a
if [ ! -f "$engine" ]; then
    mkdir -p build/tests/quickjs
    for name in quickjs dtoa libregexp libunicode cutils; do
        $cc -std=gnu17 -O2 -w -D_GNU_SOURCE -DCONFIG_VERSION='"flint"' -c quickjs/$name.c -o build/tests/quickjs/$name.o &
    done
    wait
    ar rcs "$engine" build/tests/quickjs/*.o
fi
flags="$flags -D_GNU_SOURCE -D_FORTIFY_SOURCE=0 -Iquickjs -I$out/user"
for name in appmaker runapp; do
    $cc $flags $renames -Dmain=${name}_main -c "$out/user/$name.c" -o "$out/$name.o" 2> /dev/null
done
for name in jsengine ui editor; do $cc $flags $renames -c "$out/user/$name.c" -o "$out/$name.o"; done
$cc $flags tests/maker.c ${FACES:-tests/faces.c} "$out/appinstall.o" "$out/appmaker.o" "$out/runapp.o" "$out/jsengine.o" "$out/ui.o" \
    "$out/editor.o" "$out/fli.o" "$out/open_file.o" common/format.c common/gfx.c "$engine" bearssl/build/libbearssl.a \
    $LIBS -lm -o "$out/maker"
"$out/maker"
