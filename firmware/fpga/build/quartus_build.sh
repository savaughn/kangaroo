#!/bin/sh
# Runs on the Linux build machine. Builds one Quartus project directory
# and collects the results next to it.
#
#   ./quartus_build.sh <project-dir>     (stock/ or rtl/)
#
# QUARTUS_ROOTDIR or QUARTUS_BIN can point at the install; the default is
# the newest ~/intelFPGA_lite/*/quartus/bin.
set -e
dir=${1:?project dir}
bin=${QUARTUS_BIN:-${QUARTUS_ROOTDIR:+$QUARTUS_ROOTDIR/bin}}
bin=${bin:-$(ls -d $HOME/intelFPGA_lite/*/quartus/bin 2>/dev/null | sort | tail -1)}
cd "$dir"
"$bin/quartus_sh" --version | tee build_version.txt
# The project's post-flow script (make_jic.tcl) builds the .jic; it needs
# quartus_cpf on PATH.
PATH="$bin:$PATH"; export PATH
quartus_sh --flow compile SSMaster 2>&1 | tee build.log | grep -E '^(Info|Critical|Error).*(error|warning|Fmax|slack|Successful|failed)' || true
quartus_sta SSMaster -c SSMaster --do_report_timing > /dev/null 2>&1 || true
ls -la output_files/SSMaster.rbf output_files/SSMaster.sof
md5sum output_files/SSMaster.rbf
grep -A12 'Fitter Summary' output_files/SSMaster.fit.summary || cat output_files/SSMaster.fit.summary
cat output_files/SSMaster.sta.summary
