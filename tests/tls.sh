#!/bin/sh
set -e
cd "$(dirname "$0")/.."
bundle=/etc/ssl/certs/ca-certificates.crt
[ -f "$bundle" ] || bundle=/etc/ssl/cert.pem
[ -f bearssl/inc/bearssl.h ] || make bearssl/inc/bearssl.h
make -s -C bearssl lib build/brssl > /dev/null
out=build/tests/tls
mkdir -p "$out"
{
    echo '#include <bearssl.h>'
    ./bearssl/build/brssl ta -q "$bundle"
    echo 'const br_x509_trust_anchor *const flint_trust_anchors = TAs;'
    echo 'const size_t flint_trust_anchor_count = TAs_NUM;'
} > "$out/anchors.c"
${CC:-cc} -std=gnu17 -g -O1 -w -fsanitize=address,undefined -Ibearssl/inc tests/tls.c user/tls13.c "$out/anchors.c" \
    bearssl/build/libbearssl.a -o "$out/test"
for host in ${*:-example.com github.com www.wikipedia.org}; do
    "$out/test" "$host" 443 "$host"
done
