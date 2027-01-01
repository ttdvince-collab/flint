#!/bin/sh
set -e
cd "$(dirname "$0")/.."
[ -f bearssl/inc/bearssl.h ] || make bearssl/inc/bearssl.h
make -s -C bearssl lib > /dev/null
out=build/tests/session
rm -rf "$out"
mkdir -p "$out/user"
cp user/*.h user/*.c "$out/user/"
sed -e 's/register long \(r[0-9]*\) __asm__("[^"]*")/long \1/' -e 's/__asm__ volatile.*;/result = 0;/' \
    -e 's/^void puts/int puts/' -e '/^int wait(/d' user/flint.h > "$out/user/flint.h"
cc=${CC:-cc}
flags="-std=gnu17 -g -O1 -w -D_GNU_SOURCE -D_FORTIFY_SOURCE=0 -fno-builtin -fsanitize=address,undefined"
flags="$flags -fno-sanitize-recover=undefined -Iinclude -Ibearssl/inc -I$out/user"
renames=
for name in open close read write; do renames="$renames -D$name=flint_$name"; done
for name in session network accounts vinbid ui; do $cc $flags $renames -c "$out/user/$name.c" -o "$out/$name.o"; done
$cc $flags tests/session.c tests/faces.c "$out"/*.o common/format.c common/gfx.c bearssl/build/libbearssl.a -o "$out/test"
"$out/test"
