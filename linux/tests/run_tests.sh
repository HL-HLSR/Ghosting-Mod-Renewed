#!/usr/bin/env bash
# Linux unit tests of the game's platform code (LiveSplit detector, attach handshake, pipe transport, crash handler,
# the LiveSplit overlay of libtogl.so) and of the demo command filter's engine-free part.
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

# The demo command filter's pure part (client/gh_demo_viewer_state.h): no engine, so it runs here too.
for arch in 32 64; do
    exe="$OUT/demo_filter_tests.$arch"
    if ! g++ -m$arch "${CXXFLAGS[@]}" -I"$SRC/client" "$HERE/demo_filter_tests.cpp" -o "$exe" 2>"$OUT/build.filter.$arch.log"; then
        if [ "$arch" = 32 ] && grep -q -E "cannot find|skipping incompatible|bits/" "$OUT/build.filter.$arch.log"; then
            echo "[skip] -m32: no multilib"; continue
        fi
        cat "$OUT/build.filter.$arch.log"; exit 1
    fi
    echo "== demo_filter_tests (-m$arch)"
    "$exe" || status=1
done

# The crash handler: its pure text in both builds; the handler on real crashes in the 32-bit one only (the
# game is 32-bit), with zlib (the archive), the crash window (gh_crash_dialog.cpp) and -rdynamic (frame names).
ZLIB="$SRC/../thirdparty/zlib-1.3.2"
for arch in 32 64; do
    exe="$OUT/crash_posix_tests.$arch"
    extra=()
    if [ "$arch" = 32 ]; then
        mkdir -p "$OUT/zlib32"
        for c in adler32 compress crc32 deflate trees zutil; do
            gcc -m32 -O2 -DZ_PREFIX -c "$ZLIB/$c.c" -o "$OUT/zlib32/$c.o" 2>>"$OUT/build.$arch.log" || true
        done
        extra=(-DZ_PREFIX -I"$ZLIB" -rdynamic -fno-omit-frame-pointer "$SRC/server/gh_crash_dialog.cpp" "$OUT"/zlib32/*.o)
    fi
    if ! g++ -m$arch "${CXXFLAGS[@]}" "$HERE/crash_posix_tests.cpp" "${extra[@]}" -o "$exe" 2>"$OUT/build.crash.$arch.log"; then
        if [ "$arch" = 32 ] && grep -q -E "cannot find|skipping incompatible|bits/" "$OUT/build.crash.$arch.log"; then
            echo "[skip] -m32: no multilib"; continue
        fi
        cat "$OUT/build.crash.$arch.log"; exit 1
    fi
    echo "== crash_posix_tests (-m$arch)"
    "$exe" || status=1
done
# The LiveSplit overlay of libtogl.so: its worker stops before the process exits (32-bit, as the game).
TOGL="$HERE/../togl_dxvk"
exe="$OUT/livesplit_overlay_tests.32"
if g++ -m32 -std=c++17 -O2 -g -DLIVESPLIT_OVERLAY_TESTS -I"$TOGL" -I"$TOGL/dxvk_include" -pthread \
        "$HERE/livesplit_overlay_tests.cpp" "$TOGL/livesplit_overlay.cpp" -o "$exe" 2>"$OUT/build.overlay.log"; then
    echo "== livesplit_overlay_tests (-m32)"
    "$exe" || status=1
elif grep -q -E "cannot find|skipping incompatible|bits/" "$OUT/build.overlay.log"; then
    echo "[skip] overlay: no multilib"
else
    cat "$OUT/build.overlay.log"; exit 1
fi
exit $status
