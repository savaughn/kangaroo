`timescale 1ns/1ps
module trace;
	always @(posedge tb_hub.mclk) if($realtime > 210400 && $realtime < 210540)
		$display("%0t cmd=%b ba=%0d addr=%h who=%0d kind=%0d areq=%b a_addr=%h bopen=%b sact0..3=%0d %0d %0d %0d st=%0d rdst=%b wb=%0d dv=%b",
			$realtime, tb_hub.dut._tsd.m_cmd, tb_hub.dut._tsd.m_ba, tb_hub.dut._tsd.m_addr,
			tb_hub.dut._tsd.who, tb_hub.dut._tsd.kind, tb_hub.dut._tsd.a_req, tb_hub.dut._tsd.a_addr,
			tb_hub.dut._tsd.bopen, tb_hub.dut._tsd.s_act0, tb_hub.dut._tsd.s_act1, tb_hub.dut._tsd.s_act2, tb_hub.dut._tsd.s_act3,
			tb_hub.dut.busa.state, tb_hub.ss_rd_start, tb_hub.dut.busa.wb_n, tb_hub.dut._tsd.data_valid);
endmodule
