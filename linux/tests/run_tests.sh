#!/usr/bin/env bash
# Linux unit tests of the game's platform code (LiveSplit detector, attach handshake, pipe transport).
# Built 32-bit like server.so (-m32) when multilib is present, else native; both must pass.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$HERE/../../sp/src/game"
OUT="${OUT:-$HERE/out}"
mkdir -p "$OUT"
CXXFLAGS=(-std=gnu++11 -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I"$SRC/server" -I"$SRC/shared" -pthread)
status=0
for arch in 32 64; do
    exe="$OUT/livesplit_attach_tests.$arch"
    if ! g++ -m$arch "${CXXFLAGS[@]}" "$HERE/livesplit_attach_tests.cpp" -o "$exe" 2>"$OUT/build.$arch.log"; then
        if [ "$arch" = 32 ] && grep -q -E "cannot find|skipping incompatible|bits/" "$OUT/build.$arch.log"; then
            echo "[skip] -m32: no multilib"; continue
        fi
        cat "$OUT/build.$arch.log"; exit 1
    fi
    echo "== livesplit_attach_tests (-m$arch)"
    "$exe" || status=1
done
exit $status
