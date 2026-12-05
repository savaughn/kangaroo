#!/bin/bash
#
# Native macOS (Apple Silicon or Intel) build of the sh-elf toolchain used by
# SAROO's Firm_Saturn: GCC 3.4.3 / binutils 2.15 / newlib 1.12.0, the same
# versions as GNUSH v0501 shipped with SaturnOrbit.
#
# Usage: ./build.sh            installs to ./sh-elf
#        PREFIX=/some/dir ./build.sh
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
PREFIX="${PREFIX:-$HERE/sh-elf}"
SRC="$HERE/src"
BUILD="$HERE/build"
JOBS="${JOBS:-$(sysctl -n hw.ncpu)}"
TARGET=sh-elf

BINUTILS=binutils-2.15
GCC=gcc-3.4.3
NEWLIB=newlib-1.12.0

# Old autoconf rejects VAR=value arguments, so host flags go in the environment.
# - gnu89 + -Wno-*: 2004-era C that modern clang rejects by default.
# - _FORTIFY_SOURCE=0: bfd/archive.c sprintf()s a NUL one byte past each
#   ar header field; harmless, but macOS's fortified libc aborts on it.
export CFLAGS="-O2 -std=gnu89 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 \
-Wno-implicit-function-declaration -Wno-implicit-int -Wno-int-conversion \
-Wno-incompatible-pointer-types -Wno-return-type -Wno-error"
# Target libraries are built by our own gcc 3.4, which doesn't know clang's flags.
TARGET_CFLAGS="-O2"
# Modern makeinfo can't process the 2004 texinfo sources; skip the manuals.
MAKEFLAGS_EXTRA="MAKEINFO=true"

export PATH="$PREFIX/bin:$PATH"

fetch() {
    local url=$1 sha=$2 file
    file="$SRC/$(basename "$url")"
    [ -f "$file" ] || curl -fL --retry 3 -o "$file" "$url"
    echo "$sha  $file" | shasum -a 256 -c -
}

extract() {
    local tarball=$1 dir=$2 patch=$3
    rm -rf "$SRC/$dir"
    tar -C "$SRC" -xf "$SRC/$tarball"
    chmod -R u+w "$SRC/$dir"
    # 2004 config.guess/config.sub don't know aarch64-apple-darwin.
    local cfg
    cfg="$(ls -d "$(brew --prefix)"/share/automake-*/ | tail -1)"
    find "$SRC/$dir" -name config.guess -exec cp "$cfg/config.guess" {} \;
    find "$SRC/$dir" -name config.sub -exec cp "$cfg/config.sub" {} \;
    patch -d "$SRC" -p0 < "$HERE/patches/$patch"
}

mkdir -p "$SRC" "$BUILD"

fetch https://mirrors.kernel.org/gnu/binutils/$BINUTILS.tar.bz2 \
    7b99deeba79e362b724db923d5b7afd46a4d38e922ada4054eae99b80dc9aa93
fetch https://mirrors.kernel.org/gnu/gcc/$GCC/gcc-core-3.4.3.tar.bz2 \
    42e1259c15a59096e3115eec4d0b87afd04d39567a07665ca5d9b358fd02bce0
fetch https://sourceware.org/pub/newlib/$NEWLIB.tar.gz \
    93ed7c1df0f04656b119745671b08b43befdc0a420b5752ea99ff0057f0238ea

extract $BINUTILS.tar.bz2  $BINUTILS binutils-2.15-clang.patch
extract gcc-core-3.4.3.tar.bz2 $GCC  gcc-3.4.3-darwin-arm64.patch
# Skip fixincludes. Its self-test compiles regexes for HP-UX headers that
# macOS 15's regex library rejects ("Regular expression too big"), and a
# newlib cross compiler has no system headers for it to fix. The top-level
# Makefile clears MAKEOVERRIDES, so STMP_FIXINC= on the make command line
# would not reach gcc/; blank it in gcc/Makefile.in instead.
sed -i '' 's/^STMP_FIXINC = @STMP_FIXINC@$/STMP_FIXINC =/' "$SRC/$GCC/gcc/Makefile.in"
grep -q '^STMP_FIXINC =$' "$SRC/$GCC/gcc/Makefile.in"
extract $NEWLIB.tar.gz     $NEWLIB   newlib-1.12.0-makedoc.patch

# newlib is built in-tree with gcc so libc.a comes out of one build.
ln -sfn "../$NEWLIB/newlib"   "$SRC/$GCC/newlib"
ln -sfn "../$NEWLIB/libgloss" "$SRC/$GCC/libgloss"

echo "==> binutils"
rm -rf "$BUILD/binutils" && mkdir -p "$BUILD/binutils" && cd "$BUILD/binutils"
"$SRC/$BINUTILS/configure" --target=$TARGET --prefix="$PREFIX" \
    --disable-nls --disable-werror > configure.log
make -j"$JOBS" $MAKEFLAGS_EXTRA > make.log 2>&1
make install $MAKEFLAGS_EXTRA > install.log 2>&1

echo "==> gcc + newlib"
rm -rf "$BUILD/gcc" && mkdir -p "$BUILD/gcc" && cd "$BUILD/gcc"
"$SRC/$GCC/configure" --target=$TARGET --prefix="$PREFIX" \
    --enable-languages=c --with-newlib --disable-nls --disable-shared \
    --disable-threads > configure.log
make -j"$JOBS" $MAKEFLAGS_EXTRA CFLAGS_FOR_TARGET="$TARGET_CFLAGS" > make.log 2>&1
make install $MAKEFLAGS_EXTRA CFLAGS_FOR_TARGET="$TARGET_CFLAGS" > install.log 2>&1

echo
"$PREFIX/bin/$TARGET-gcc" --version | head -1
echo "Installed to $PREFIX"
echo "Add to your shell:  export PATH=\"$PREFIX/bin:\$PATH\""
