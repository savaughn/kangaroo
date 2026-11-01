`timescale 1ns/1ps
// Debug (stock memhub): follow one word through the bus-A cache.
module watch_stock;
	wire[25:0] W = `WATCH;
	always @(posedge tb_hub.mclk) begin
		if(tb_hub.dut.cache_update_b && tb_hub.addr_b[25:3]==W[25:3])
			$display("%0t B write posts cross-update word %0d data=%h (A line %h valid %b dcnt %0d data_valid_a %b)", $realtime, tb_hub.addr_b[2:1], tb_hub.wdata_b,
				tb_hub.dut._cha.cache_addr, tb_hub.dut._cha.cache_valid, tb_hub.dut._cha.dcnt, tb_hub.dut.data_valid_a);
		if(tb_hub.dut.cmd_ack && tb_hub.dut.cmd_addr[25:3]==W[25:3])
			$display("%0t SDRAM %s for bus %s", $realtime, tb_hub.dut.cmd_req[1]&!tb_hub.dut.cmd_req[0] ? "READ" : "WRITE", tb_hub.dut.act_ab ? "B" : "A");
		if(tb_hub.dut.data_valid_a && tb_hub.dut._cha.cache_addr==W[25:3])
			$display("%0t A fill word %0d = %h", $realtime, tb_hub.dut._cha.dcnt, tb_hub.dut.cmd_dout);
		if(tb_hub.ss_rd_start && tb_hub.ss_ram_addr[25:3]==W[25:3])
			$display("%0t SAT read %h (A line %h valid %b data %h)", $realtime, tb_hub.ss_ram_addr, tb_hub.dut._cha.cache_addr, tb_hub.dut._cha.cache_valid, tb_hub.dut._cha.cache_data1d);
	end
endmodule
