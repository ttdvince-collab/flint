#!/bin/sh
set -e
cd "$(dirname "$0")/.."
source_dir=${1:-.}
out=${OUT:-build/tests/kernel}
rm -rf "$out"
mkdir -p "$out"
cp "$source_dir"/kernel/*.c "$source_dir"/kernel/*.h "$out"/
sed 's/__asm__ .*;/;/' "$source_dir/kernel/kernel.h" > "$out/kernel.h"
sed 's/__asm__ .*;/;/' "$source_dir/kernel/clock.c" > "$out/clock.c"
objects=
for name in heap fs fat perm window elf net tcp clock block update syscall; do
    ${CC:-cc} -std=gnu17 -g -O1 -w -fsanitize=address,undefined -fno-builtin -I"$source_dir/include" -c "$out/$name.c" -o "$out/$name.o" &
    objects="$objects $out/$name.o"
done
wait
${CC:-cc} -std=gnu17 -g -O1 -w -fsanitize=address,undefined -fno-builtin -I"$source_dir/include" -I"$out" \
    tests/kernel.c tests/stubs.c "$source_dir/common/format.c" $objects -o "$out/test"
if [ -n "$2" ]; then "$out/test" "$2"; else "$out/test"; fi
