# quartus_sta -t paths.tcl : worst setup paths of the slow 85C corner
project_open SSMaster
create_timing_netlist -model slow
read_sdc
update_timing_netlist
report_timing -setup -npaths 30 -detail summary -file output_files/worst_paths.txt
