#!/bin/sh
# Usage: sim/run.sh [stock|new] [seed] [nops] [extra iverilog -D/-P flags]
# Builds and runs tb_hub against the stock or the new memhub.
cd "$(dirname "$0")"
which=${1:-new}; seed=${2:-1}; nops=${3:-20000}; shift 3 2>/dev/null
if [ "$which" = stock ]; then
	mkdir -p out/stock
	for f in memhub tsdram cacheblk cachebus; do python3 hoist.py ../stock/$f.v out/stock/$f.v; done
	src="out/stock/memhub.v out/stock/tsdram.v out/stock/cacheblk.v out/stock/cachebus.v"; def=-DSTOCK
else
	src="../rtl/memhub.v ../rtl/tsdram.v ../rtl/cacheblk.v ../rtl/cachebus.v"; def=
fi
mkdir -p out
iverilog -g2005 -Wall -Wno-timescale -o out/tb_$which.vvp $def -DSEED=$seed -DNOPS=$nops "$@" \
	tb_hub.v sdram_model.v $src || exit 1
vvp -n out/tb_$which.vvp
