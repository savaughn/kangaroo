`timescale 1ns/1ps
// Debug: follow one word (WATCH = byte address) through both buses.
module watch;
	wire[25:0] W = `WATCH;
	always @(posedge tb_hub.mclk) begin
		if(tb_hub.dut.wr_done && tb_hub.dut.wr_addr[25:1]==W[25:1])
			$display("%0t wr_done ab=%0d data=%h mask=%b", $realtime, tb_hub.dut.wr_ab, tb_hub.dut.wr_data, tb_hub.dut.wr_mask);
		if(tb_hub.dut.cache_update_a && tb_hub.dut.upd_addr_a[25:3]==W[25:3])
			$display("%0t A own update addr=%h data=%h", $realtime, tb_hub.dut.upd_addr_a, tb_hub.dut.upd_data_a);
		if(tb_hub.dut.cache_invalid_a && tb_hub.dut.inv_addr_a[25:3]==W[25:3])
			$display("%0t A invalidate -> line %h", $realtime, tb_hub.dut.inv_addr_a);
		if(tb_hub.dut.data_valid_a && tb_hub.dut._cha.cache_addr==W[25:3] && tb_hub.dut.data_idx==W[2:1])
			$display("%0t A fill word=%h keep=%b valid=%b", $realtime, tb_hub.dut.cmd_dout, tb_hub.dut._cha.keep, tb_hub.dut._cha.cache_valid);
		if(tb_hub.cs_b && (tb_hub.rd_b||tb_hub.wr_b) && tb_hub.addr_b[25:1]==W[25:1])
			$display("%0t MCU %s data=%h mask=%b", $realtime, tb_hub.wr_b ? "write" : "read", tb_hub.wdata_b, tb_hub.mask_b);
		if(tb_hub.ss_rd_start && tb_hub.ss_ram_addr[25:3]==W[25:3])
			$display("%0t SAT read %h (cache line %h valid %b data %h)", $realtime, tb_hub.ss_ram_addr, tb_hub.dut._cha.cache_addr, tb_hub.dut._cha.cache_valid, tb_hub.dut._cha.cache_data1d);
	end
endmodule
