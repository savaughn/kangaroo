#!/bin/sh
# Builds ./ssrun: Mednafen 1.32.1's Saturn core (with the SAROO CD-block
# bridge) and the headless driver in driver/. Re-run after changing
# firmware/mcu; only what changed is rebuilt.
set -e
cd "$(dirname "$0")"
TOP=$PWD
SRC=$TOP/mednafen-1.32.1
B=$TOP/build
JOBS=$(sysctl -n hw.ncpu 2>/dev/null || echo 4)

if [ ! -f "$B/Makefile" ]; then
	mkdir -p "$B"
	(cd "$B" && PKG_CONFIG_PATH=/opt/homebrew/lib/pkgconfig \
		CPPFLAGS="-I/opt/homebrew/include" LDFLAGS="-L/opt/homebrew/lib" \
		"$SRC/configure" --enable-ss --disable-apple2 --disable-gb --disable-gba \
		--disable-lynx --disable-md --disable-nes --disable-ngp --disable-pce \
		--disable-pce-fast --disable-pcfx --disable-psx --disable-sasplay --disable-sms \
		--disable-snes --disable-snes-faust --disable-vb --disable-wswan \
		--disable-debugger --disable-fancy-scalers --disable-ssfplay \
		--with-external-lzo)
fi

# Our firmware's CD block, for the host.
make -s -C saroo BUILD="$B/saroo"
FWLIB=$B/saroo/libsaroo_fw.a

# Mednafen (also links its own SDL frontend, src/mednafen, which is unused).
make -s -C "$B" -j"$JOBS" LIBS="$FWLIB" >/dev/null

# The headless driver, linked against the same objects minus the SDL frontend.
cd "$B/src"
MK="make -s -f $TOP/driver/vars.mk"
CXX=$($MK print-cxx)
LD=$($MK print-ld)
OBJS=$($MK print-objs)
LDADD=$($MK print-ldadd | sed -e 's|drivers/libmdfnsdl.a||' -e 's|sexyal/libsexyal.a||' -e 's|-lSDL2||')

if [ ! -f ssrun.o ] || [ "$TOP/driver/ssrun.cpp" -nt ssrun.o ]; then
	$CXX -c "$TOP/driver/ssrun.cpp" -o ssrun.o
fi
$LD -o "$TOP/ssrun" ssrun.o $OBJS $LDADD "$FWLIB" 2>&1 | grep -v 'no_pie ignored' || true
echo "built $TOP/ssrun"
