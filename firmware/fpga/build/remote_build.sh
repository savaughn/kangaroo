#!/bin/sh
# Mac side: copies firmware/fpga/{stock,rtl} to the Linux machine, builds
# both there, and copies the bitstreams and reports back into
# firmware/fpga/out/<stock|rtl>/.
#
#   LINUX=user@linux-host.local ./remote_build.sh [stock] [rtl]
#
# The Mac copy (and SAROO/FPGA) is never modified.
set -e
host=${LINUX:?set LINUX=user@host}
here=$(cd "$(dirname "$0")/.." && pwd)
dest=${REMOTE_DIR:-saroo-fpga}
targets=${*:-stock rtl}
ssh "$host" "mkdir -p $dest"
scp -q "$here/build/quartus_build.sh" "$host:$dest/"
for t in $targets; do
	rsync -a --delete --exclude db --exclude incremental_db --exclude output_files \
		"$here/$t/" "$host:$dest/$t/"
	ssh "$host" "cd $dest && sh quartus_build.sh $t" | tee "$here/build/$t.summary.txt"
	mkdir -p "$here/out/$t"
	for f in output_files/SSMaster.rbf output_files/SSMaster.sof output_files/ssmaster.jic \
		output_files/SSMaster.fit.summary output_files/SSMaster.sta.summary \
		output_files/SSMaster.sta.rpt build_version.txt; do
		scp -q "$host:$dest/$t/$f" "$here/out/$t/"
	done
done
