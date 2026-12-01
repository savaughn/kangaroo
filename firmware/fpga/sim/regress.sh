#!/bin/bash
# Regression for the new memhub plus the stock reference runs.
# Writes logs/regress_*.log and prints one line per run.
cd "$(dirname "$0")"
mkdir -p logs
run() {   # name design seed ops defines...
	local name=$1 d=$2 seed=$3 ops=$4; shift 4
	./run.sh $d $seed $ops "$@" > logs/regress_$name.log 2>&1
	local reads=$(grep -h 'phase [123]:' logs/regress_$name.log | awk '{s+=$5} END {print s}')
	local bad=$(grep -h 'phase [123]:' logs/regress_$name.log | awk '{s+=$10+$12} END {print s}')
	local worst=$(grep -h 'phase [123]:' logs/regress_$name.log | sed 's/.*max CS->data \([0-9.]*\).*/\1/' | sort -n | tail -1)
	local dl=$(grep -h 'phase 1:' logs/regress_$name.log | sed 's/.*deadline \([0-9.]*\).*/\1/')
	local bfail=$(grep -h 'B ops' logs/regress_$name.log | awk '{s+=$5} END {print s}')
	local bwait=$(grep -h 'B ops' logs/regress_$name.log | awk '{if($8+0>m)m=$8+0} END {print m}')
	local res=$(grep -h RESULT logs/regress_$name.log)
	printf "%-22s reads %6s bad %5s worst %6s/%6s ns  STM32 fail %3s maxwait %4s  %s\n" \
		"$name" "$reads" "$bad" "$worst" "$dl" "$bfail" "$bwait" "$res"
}
run new_s21            new 21 12000
run new_s22            new 22 12000
run new_s23            new 23 12000
run new_gap1_s11       new 11 12000 -DCS_GAP_=1
run new_gap1_s12       new 12 12000 -DCS_GAP_=1
run new_352_s31        new 31 12000 -DTAB_NS=37.25
run new_nw8_s41        new 41 8000  -DNW_=8
run new_nw15_s42       new 42 8000  -DNW_=15
# write data that settles late: valid just under 80 ns after CS falls
run new_wd79_s61       new 61 12000 -DWDATA_DELAY_NS=79.9
run new_wd79_352_s62   new 62 12000 -DWDATA_DELAY_NS=79.9 -DTAB_NS=37.25
# the same with no precharge clock after a write (A0WPC=0) and a 1-clock gap
run new_wd79_tight_s63 new 63 12000 -DWDATA_DELAY_NS=79.9 -DWR_TIGHT -DCS_GAP_=1
run new_wd79_tight_s26 new 26 12000 -DWDATA_DELAY_NS=79.9 -DWR_TIGHT -DCS_GAP_=1 -DTAB_NS=37.25
# short write cycles (CS low 70 ns): sampling stops when CS rises
run new_wshort_s64     new 64 12000 -DNWW_=1 -DWDATA_DELAY_NS=45 -DWR_TIGHT
# limits (expected to fail)
run lim_wd90_s65       new 65 8000  -DWDATA_DELAY_NS=90
run lim_rdlead0_s51    new 51 8000  -DRD_LEAD_=0
run lim_gwin2_gap1_s52 new 52 8000  -DG_WIN_=2 -DCS_GAP_=1
run lim_nw2_s53        new 53 8000  -DNW_=2
# stock reference
run stock_s21          stock 21 12000
run stock_nw8_s41      stock 41 8000 -DNW_=8
run stock_nw15_s42     stock 42 8000 -DNW_=15
# backup RAM cart window (whole SSMaster top, tb_bk.v)
runbk() {   # name seed nrand [flags]
	./run_bk.sh $2 $3 $4 > logs/regress_$1.log 2>&1
	printf "%-22s %s  %s\n" "$1" "$(grep -h 'checks,' logs/regress_$1.log)" "$(grep -h RESULT logs/regress_$1.log)"
}
runbk bk_s1            1 3000
runbk bk_s2            2 3000
runbk bk_s3            3 3000
runbk bk_nomcu_s7      7 3000 -DNOMCU
# seeds that used to show late CS1 reads (CS1 fell on a clock edge, SAVES.md)
runbk bk_s7            7 3000
runbk bk_s10           10 3000
runbk bk_s11           11 3000
runbk bk_s15           15 3000
# cart and backup writes with the data valid just under 80 ns after CS
runbk bk_wd79_s1       1 3000 -DWDATA_DELAY_NS=79.9
runbk bk_wd79_s7       7 3000 -DWDATA_DELAY_NS=79.9
