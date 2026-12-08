#!/usr/bin/env bash
set -euo pipefail

# Reproducible Linux 32-bit build script for Ghosting Mod: Renewed + Vulkan DXVK ToGL bridge.
# Requires 32-bit GCC multilib (gcc/g++ -m32) and Valve's VPC (sp/src/devtools/bin/vpc_linux).
# Optional: set INSTALL_DIR=/path/to/ghosting-renewed-linux to install built binaries.

LINUX_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$LINUX_DIR/.." && pwd)"
SP_SRC="$REPO_ROOT/sp/src"
OUT_DIR="$LINUX_DIR/out"
JOBS="${JOBS:-$(nproc)}"

mkdir -p "$OUT_DIR/bin"

echo "=== [1/5] Building glibc __*_finite math compatibility object ==="
gcc -m32 -O2 -march=pentium4 -mtune=generic -fPIC -c "$LINUX_DIR/math_finite_compat.c" -o "$OUT_DIR/math_finite_compat.o"

echo "=== [2/5] Building Vulkan DXVK ToGL bridge (libtogl.so) & tcmalloc/locale shim ==="
make -C "$LINUX_DIR/togl_dxvk" -j"$JOBS"
cp -f "$LINUX_DIR/togl_dxvk/libtogl.so" "$OUT_DIR/bin/libtogl.so"
gcc -m32 -O2 -march=pentium4 -mtune=generic -fPIC -shared -shared-libgcc -Wl,-z,relro,-z,now "$LINUX_DIR/togl_dxvk/tcmalloc_stub.c" -ldl -o "$OUT_DIR/bin/libtcmalloc_minimal.so.4"

COMMON_EXTRA_CFLAGS="-march=pentium4 -mtune=generic -D_GLIBCXX_USE_CXX11_ABI=0 -fno-lifetime-dse -fno-delete-null-pointer-checks -Wno-narrowing -Wno-format-security -Wno-register -Wno-class-memaccess -Wno-nonnull-compare -Wno-deprecated-declarations -Wno-address"
COMMON_EXTRA_LDFLAGS="$OUT_DIR/math_finite_compat.o -shared-libgcc -Wl,-z,relro,-z,now"
COMMON_CC="gcc -std=gnu99 -Wno-incompatible-pointer-types"

echo "=== [3/5] Generating makefiles via vpc_linux & building vgui_controls.a ==="
(
    cd "$SP_SRC"
    ./devtools/bin/vpc_linux /hl2 +vgui_controls +client +server /mksln games
)
make -C "$SP_SRC/vgui2/vgui_controls" -j"$JOBS" -f vgui_controls_linux32.mak \
    CC="$COMMON_CC" CXX=g++ \
    GCC_ExtraCompilerFlags="$COMMON_EXTRA_CFLAGS"

echo "=== [4/5] Building client.so ==="
rm -f "$OUT_DIR/bin/client.so" "$OUT_DIR/bin/client_srv.so"
make -C "$SP_SRC/game/client" -j"$JOBS" -f client_linux32_hl2.mak \
    CC="$COMMON_CC" CXX=g++ \
    GCC_ExtraCompilerFlags="$COMMON_EXTRA_CFLAGS" \
    GCC_ExtraLinkerFlags="$COMMON_EXTRA_LDFLAGS"

echo "=== [5/5] Building server.so ==="
rm -f "$OUT_DIR/bin/server.so" "$OUT_DIR/bin/server_srv.so"
make -C "$SP_SRC/game/server" -j"$JOBS" -f server_linux32_hl2.mak \
    CC="$COMMON_CC" CXX=g++ \
    GCC_ExtraCompilerFlags="$COMMON_EXTRA_CFLAGS" \
    GCC_ExtraLinkerFlags="$COMMON_EXTRA_LDFLAGS"

if [ "${BUILD_EPISODIC:-0}" = "1" ]; then
    echo "=== [Extra] Building episodic client.so & server.so ==="
    mkdir -p "$OUT_DIR/episodic/bin" "$OUT_DIR/.hl2_backup"
    cp -f "$OUT_DIR/bin/client.so" "$OUT_DIR/.hl2_backup/client.so"
    cp -f "$OUT_DIR/bin/server.so" "$OUT_DIR/.hl2_backup/server.so"
    # The .dbg files too: the episodic build overwrites them, and a HL2 .so then has another build's symbols.
    cp -f "$OUT_DIR/bin/client.so.dbg" "$OUT_DIR/bin/server.so.dbg" "$OUT_DIR/.hl2_backup/"
    rm -f "$OUT_DIR/bin/client.so" "$OUT_DIR/bin/client_srv.so" \
          "$OUT_DIR/bin/server.so" "$OUT_DIR/bin/server_srv.so"
    (
        cd "$SP_SRC"
        ./devtools/bin/vpc_linux /episodic +client +server /mksln games_episodic
    )
    make -C "$SP_SRC/game/client" -j"$JOBS" -f client_linux32_episodic.mak \
        CC="$COMMON_CC" CXX=g++ \
        GCC_ExtraCompilerFlags="$COMMON_EXTRA_CFLAGS" \
        GCC_ExtraLinkerFlags="$COMMON_EXTRA_LDFLAGS"
    cp -f "$OUT_DIR/bin/client.so" "$OUT_DIR/bin/client.so.dbg" "$OUT_DIR/episodic/bin/"
    make -C "$SP_SRC/game/server" -j"$JOBS" -f server_linux32_episodic.mak \
        CC="$COMMON_CC" CXX=g++ \
        GCC_ExtraCompilerFlags="$COMMON_EXTRA_CFLAGS" \
        GCC_ExtraLinkerFlags="$COMMON_EXTRA_LDFLAGS"
    cp -f "$OUT_DIR/bin/server.so" "$OUT_DIR/bin/server.so.dbg" "$OUT_DIR/episodic/bin/"
    # Restore stripped HL2 outputs into $OUT_DIR/bin so default outputs stay HL2.
    cp -f "$OUT_DIR/.hl2_backup/client.so" "$OUT_DIR/bin/client.so"
    cp -f "$OUT_DIR/.hl2_backup/client.so" "$OUT_DIR/bin/client_srv.so"
    cp -f "$OUT_DIR/.hl2_backup/server.so" "$OUT_DIR/bin/server.so"
    cp -f "$OUT_DIR/.hl2_backup/server.so" "$OUT_DIR/bin/server_srv.so"
    for m in client server; do
        cp -f "$OUT_DIR/.hl2_backup/$m.so.dbg" "$OUT_DIR/bin/$m.so.dbg"
        cp -f "$OUT_DIR/.hl2_backup/$m.so.dbg" "$OUT_DIR/bin/${m}_srv.so.dbg"
    done
    rm -rf "$OUT_DIR/.hl2_backup"
fi

echo "=== Build outputs ==="
ls -lh "$OUT_DIR/bin/libtogl.so" "$OUT_DIR/bin/libtcmalloc_minimal.so.4" \
       "$OUT_DIR/bin/client.so" "$OUT_DIR/bin/server.so"

if [ -n "${INSTALL_DIR:-}" ]; then
    echo "=== Installing to $INSTALL_DIR ==="
    cp -v "$OUT_DIR/bin/libtogl.so" "$INSTALL_DIR/bin/libtogl.so"
    cp -v "$OUT_DIR/bin/libtcmalloc_minimal.so.4" "$INSTALL_DIR/bin/libtcmalloc_minimal.so.4"
    cp -v "$OUT_DIR/bin/client.so" "$INSTALL_DIR/ghostingmod/bin/client.so"
    cp -v "$OUT_DIR/bin/server.so" "$INSTALL_DIR/ghostingmod/bin/server.so"

    echo "=== Installing 20th Anniversary VGUI assets & mod cfgs to $INSTALL_DIR/ghostingmod ==="
    mkdir -p "$INSTALL_DIR/ghostingmod/resource/ui" "$INSTALL_DIR/ghostingmod/scripts" "$INSTALL_DIR/ghostingmod/materials/vgui" "$INSTALL_DIR/ghostingmod/cfg"
    cp -rf "$REPO_ROOT/sp/game/mod_hl2/resource/"* "$INSTALL_DIR/ghostingmod/resource/"
    cp -rf "$REPO_ROOT/sp/game/mod_hl2/classic_font" "$INSTALL_DIR/ghostingmod/"   # gh_classic_font 1
    cp -f  "$REPO_ROOT/sp/game/mod_hl2/scripts/HudLayout.res" \
           "$REPO_ROOT/sp/game/mod_hl2/scripts/HudAnimations.txt" \
           "$REPO_ROOT/sp/game/mod_hl2/scripts/hud_textures.txt" \
           "$INSTALL_DIR/ghostingmod/scripts/"
    cp -rf "$REPO_ROOT/sp/game/mod_hl2/materials/vgui/"* "$INSTALL_DIR/ghostingmod/materials/vgui/"
    for cfg in valve.rc sourceoptimizetool_autoload.cfg sourceoptimizetool_fast.cfg sourceghostingtool_autoload.cfg sourceghostingtool_fast.cfg; do
        [ -f "$REPO_ROOT/sp/game/mod_hl2/cfg/$cfg" ] && cp -f "$REPO_ROOT/sp/game/mod_hl2/cfg/$cfg" "$INSTALL_DIR/ghostingmod/cfg/$cfg"
    done

    if [ -f "$OUT_DIR/episodic/bin/client.so" ] || [ -f "$OUT_DIR/episodic/bin/server.so" ]; then
        mkdir -p "$INSTALL_DIR/bin/episodic"
        [ -f "$OUT_DIR/episodic/bin/client.so" ] && cp -v "$OUT_DIR/episodic/bin/client.so" "$INSTALL_DIR/bin/episodic/client.so"
        [ -f "$OUT_DIR/episodic/bin/server.so" ] && cp -v "$OUT_DIR/episodic/bin/server.so" "$INSTALL_DIR/bin/episodic/server.so"
        if [ -f "$OUT_DIR/bin/sourceoptimizetool.so" ]; then
            cp -v "$OUT_DIR/bin/sourceoptimizetool.so" "$INSTALL_DIR/bin/episodic/sourceoptimizetool.so"
        elif [ -f "$INSTALL_DIR/ghostingmod/bin/sourceoptimizetool.so" ]; then
            cp -v "$INSTALL_DIR/ghostingmod/bin/sourceoptimizetool.so" "$INSTALL_DIR/bin/episodic/sourceoptimizetool.so"
        fi
    fi

    for EP_DIR in episodic ep2; do
        if [ -d "$INSTALL_DIR/$EP_DIR" ]; then
            echo "=== Installing VGUI assets & mod cfgs to $INSTALL_DIR/$EP_DIR ==="
            mkdir -p "$INSTALL_DIR/$EP_DIR/resource/ui" "$INSTALL_DIR/$EP_DIR/scripts" \
                     "$INSTALL_DIR/$EP_DIR/materials/vgui/chapters" "$INSTALL_DIR/$EP_DIR/materials/vgui/resource" \
                     "$INSTALL_DIR/$EP_DIR/cfg"
            cp -rf "$REPO_ROOT/sp/game/mod_episodic/resource/"* "$INSTALL_DIR/$EP_DIR/resource/"
            cp -rf "$REPO_ROOT/sp/game/mod_episodic/classic_font" "$INSTALL_DIR/$EP_DIR/"   # gh_classic_font 1
            cp -f  "$REPO_ROOT/sp/game/mod_episodic/scripts/HudLayout.res" \
                   "$REPO_ROOT/sp/game/mod_episodic/scripts/HudAnimations.txt" \
                   "$REPO_ROOT/sp/game/mod_episodic/scripts/hud_textures.txt" \
                   "$INSTALL_DIR/$EP_DIR/scripts/"
            cp -rf "$REPO_ROOT/sp/game/mod_episodic/materials/vgui/resource/"* "$INSTALL_DIR/$EP_DIR/materials/vgui/resource/"
            for cfg in valve.rc sourceoptimizetool_autoload.cfg sourceoptimizetool_fast.cfg sourceghostingtool_autoload.cfg sourceghostingtool_fast.cfg; do
                [ -f "$REPO_ROOT/sp/game/mod_episodic/cfg/$cfg" ] && cp -f "$REPO_ROOT/sp/game/mod_episodic/cfg/$cfg" "$INSTALL_DIR/$EP_DIR/cfg/$cfg"
            done
            if [ "$EP_DIR" = "ep2" ]; then
                cp -rf "$REPO_ROOT/sp/game/mod_episodic/materials/vgui/ep2/chapters/"* "$INSTALL_DIR/$EP_DIR/materials/vgui/chapters/"
            else
                cp -rf "$REPO_ROOT/sp/game/mod_episodic/materials/vgui/chapters/"* "$INSTALL_DIR/$EP_DIR/materials/vgui/chapters/"
            fi
            if [ -f "$OUT_DIR/episodic/bin/client.so" ]; then
                mkdir -p "$INSTALL_DIR/$EP_DIR/bin"
                cp -v "$OUT_DIR/episodic/bin/client.so" "$INSTALL_DIR/$EP_DIR/bin/client.so"
            fi
            if [ -f "$OUT_DIR/episodic/bin/server.so" ]; then
                mkdir -p "$INSTALL_DIR/$EP_DIR/bin"
                cp -v "$OUT_DIR/episodic/bin/server.so" "$INSTALL_DIR/$EP_DIR/bin/server.so"
            fi
            if [ -f "$INSTALL_DIR/bin/episodic/sourceoptimizetool.so" ]; then
                mkdir -p "$INSTALL_DIR/$EP_DIR/bin"
                cp -v "$INSTALL_DIR/bin/episodic/sourceoptimizetool.so" "$INSTALL_DIR/$EP_DIR/bin/sourceoptimizetool.so"
            fi
        fi
    done
fi

echo "=== Done ==="
