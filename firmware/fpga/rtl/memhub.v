///////////////////////////////////////////////////////
// Module: Dual Master Bus system                    //
///////////////////////////////////////////////////////

// Bus A: Saturn A-bus (CS0). Bus B: STM32 FSMC.
//
// Stock memhub picked one command at a time and ran it to the end, so a
// Saturn read could wait behind an STM32 command, then a refresh, then its
// own row activate. Here the request manager is gone: both buses talk to
// tsdram directly, which gives bus A every cycle it asks for and lets bus B
// and refresh in only while the A-bus is quiet (guard_ok).
//
// guard_ok: the A-bus can't present a read request within the next five
// clocks. The SCU drives RD one A-bus clock (about 35 ns) before CS, and
// after a cycle CS stays high for at least G_WIN clocks' worth of time
// (precharge cycle), so:
//   - RD and CS both high (synchronised): the earliest rd_start is five
//     mclk away;
//   - CS has just gone high: the next CS can't fall for a while (G_WIN).
// Writes need no guard: they are posted.
//
// a_late counts Saturn reads whose data was not ready within LATE_LIMIT
// clocks of rd_start, plus posted-write overflows. ref_forced counts
// refreshes that had to run without the guard. Both read back through
// the STM32 status register 0x2e.

module memhub(
	reset, clk,
	cs_a, rd_a, wr_a, mask_a, nwait_a, addr_a, wdata_a, rdata_a,
	cs_b, rd_b, wr_b, mask_b, nwait_b, addr_b, wdata_b, rdata_b,
	sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_addr, sd_ba, sd_dqm, sd_data,
	ext_refresh, reg_sdram,
	abus_rd_sync, abus_cs_sync, a_hold,
	stat
);

`ifdef G_WIN_
	parameter G_WIN = `G_WIN_;
`else
	parameter G_WIN = 0;
`endif
	parameter LATE_LIMIT = 10;

///////////////////////////////////////////////////////
// Pins                                              //
///////////////////////////////////////////////////////

	// system
	input reset;
	input clk;

	// bus a
	input cs_a;
	input rd_a;
	input wr_a;
	input[1:0] mask_a;
	output nwait_a;
	input[25:0] addr_a;
	input[15:0] wdata_a;
	output[15:0] rdata_a;

	// bus b
	input cs_b;
	input rd_b;
	input wr_b;
	input[1:0] mask_b;
	output nwait_b;
	input[25:0] addr_b;
	input[15:0] wdata_b;
	output[15:0] rdata_b;

	// sdram
	output sd_cke;
	output sd_cs;
	output sd_ras;
	output sd_cas;
	output sd_we;
	output[12:0] sd_addr;
	output[ 1:0] sd_ba;
	output[ 1:0] sd_dqm;
	inout [15:0] sd_data;
	input ext_refresh;
	input [11:0] reg_sdram;

	// A-bus activity, synchronised to clk (1 = high/inactive)
	input abus_rd_sync;
	input abus_cs_sync;

	// bus A's address was selected late: no command from it this clock
	input a_hold;

	output[15:0] stat;


///////////////////////////////////////////////////////
// shared nets                                       //
///////////////////////////////////////////////////////

	wire data_valid, data_ab;
	wire[ 1:0] data_idx;
	wire[15:0] cmd_dout;
	wire[15:0] sd_dout;
	wire sd_oe;
	wire wr_done, wr_ab;
	wire[25:0] wr_addr;
	wire[ 1:0] wr_mask;
	wire[15:0] wr_data;
	wire ref_forced;

	wire data_valid_a = data_valid && data_ab==0;
	wire data_valid_b = data_valid && data_ab==1;
	wire wr_done_a = wr_done && wr_ab==0;
	wire wr_done_b = wr_done && wr_ab==1;


///////////////////////////////////////////////////////
// A-bus guard                                       //
///////////////////////////////////////////////////////

	reg[2:0] cs_high;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			cs_high <= 3'h7;
		end else if(abus_cs_sync==0) begin
			cs_high <= 0;
		end else if(cs_high!=3'h7) begin
			cs_high <= cs_high+1'b1;
		end
	end

	wire guard_ok = (abus_rd_sync && abus_cs_sync) ||
	                (abus_cs_sync && cs_high>=1 && cs_high<=G_WIN);


///////////////////////////////////////////////////////
// bus A                                             //
///////////////////////////////////////////////////////

	wire a_req, a_we, a_new, a_ack;
	wire[ 1:0] a_mask;
	wire[25:0] a_addr;
	wire[15:0] a_din;
	wire cache_invalid_a, cache_update_a;
	wire[25:0] inv_addr_a, upd_addr_a;
	wire[ 1:0] upd_mask_a;
	wire[15:0] upd_data_a;
	wire[25:3] cache_addr_a;
	wire[63:0] cache_data1d_a;
	wire[ 3:0] cache_valid_a;
	wire line_ok_a, fill_busy_a;
	wire fill_we_a;
	wire[ 1:0] fill_idx_a;
	wire[15:0] fill_data_a;
	wire late_a;

	cachebus #(.POSTED(1)) busa(reset, clk,
		cs_a, rd_a, wr_a, mask_a, nwait_a, addr_a, wdata_a, rdata_a,
		a_req, a_we, a_mask, a_addr, a_din, a_new, a_ack,
		cache_invalid_a, inv_addr_a, cache_update_a, upd_mask_a, upd_addr_a, upd_data_a,
		cache_addr_a, cache_data1d_a, cache_valid_a, line_ok_a, fill_busy_a,
		fill_we_a, fill_idx_a, fill_data_a,
		late_a
	);

	cacheblk _cha(reset, clk,
		cache_addr_a, cache_data1d_a, cache_valid_a, line_ok_a, fill_busy_a,
		data_valid_a, cmd_dout, data_idx,
		cache_update_a, upd_mask_a, upd_addr_a, upd_data_a,
		wr_done_b, wr_mask, wr_addr, wr_data,
		cache_invalid_a, inv_addr_a,
		fill_we_a, fill_idx_a, fill_data_a
	);


///////////////////////////////////////////////////////
// bus B                                             //
///////////////////////////////////////////////////////

	wire b_req, b_we, b_new, b_ack;
	wire[ 1:0] b_mask;
	wire[25:0] b_addr;
	wire[15:0] b_din;
	wire cache_invalid_b, cache_update_b;
	wire[25:0] inv_addr_b, upd_addr_b;
	wire[ 1:0] upd_mask_b;
	wire[15:0] upd_data_b;
	wire[25:3] cache_addr_b;
	wire[63:0] cache_data1d_b;
	wire[ 3:0] cache_valid_b;
	wire line_ok_b, fill_busy_b;
	wire fill_we_b;
	wire[ 1:0] fill_idx_b;
	wire[15:0] fill_data_b;
	wire late_b;

	cachebus #(.POSTED(0)) busb(reset, clk,
		cs_b, rd_b, wr_b, mask_b, nwait_b, addr_b, wdata_b, rdata_b,
		b_req, b_we, b_mask, b_addr, b_din, b_new, b_ack,
		cache_invalid_b, inv_addr_b, cache_update_b, upd_mask_b, upd_addr_b, upd_data_b,
		cache_addr_b, cache_data1d_b, cache_valid_b, line_ok_b, fill_busy_b,
		fill_we_b, fill_idx_b, fill_data_b,
		late_b
	);

	cacheblk _chb(reset, clk,
		cache_addr_b, cache_data1d_b, cache_valid_b, line_ok_b, fill_busy_b,
		data_valid_b, cmd_dout, data_idx,
		cache_update_b, upd_mask_b, upd_addr_b, upd_data_b,
		wr_done_a, wr_mask, wr_addr, wr_data,
		cache_invalid_b, inv_addr_b,
		fill_we_b, fill_idx_b, fill_data_b
	);


///////////////////////////////////////////////////////
// sdram controller                                  //
///////////////////////////////////////////////////////

	tsdram _tsd(
		reset, clk, reg_sdram,
		ext_refresh, guard_ok,
		a_req, a_we, a_mask, a_addr, a_din, a_new | a_hold, a_ack,
		b_req, b_we, b_mask, b_addr, b_din, b_ack,
		cmd_dout, data_valid, data_ab, data_idx,
		wr_done, wr_ab, wr_addr, wr_mask, wr_data,
		ref_forced,
		sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_addr, sd_ba, sd_dqm, sd_data, sd_dout, sd_oe
	);

	assign sd_data = (sd_oe)? sd_dout : 16'hzzzz;


///////////////////////////////////////////////////////
// diagnostics                                       //
///////////////////////////////////////////////////////

	reg[3:0] a_wait;
	reg[7:0] a_late_cnt;
	reg[7:0] ref_forced_cnt;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			a_wait <= 0;
			a_late_cnt <= 0;
			ref_forced_cnt <= 0;
		end else begin
			if(nwait_a==0) begin
				if(a_wait!=4'hf) a_wait <= a_wait+1'b1;
			end else begin
				a_wait <= 0;
			end

			if((late_a || (nwait_a==0 && a_wait==LATE_LIMIT-1)) && a_late_cnt!=8'hff)
				a_late_cnt <= a_late_cnt+1'b1;
			if(ref_forced && ref_forced_cnt!=8'hff)
				ref_forced_cnt <= ref_forced_cnt+1'b1;
		end
	end

	assign stat = {a_late_cnt, ref_forced_cnt};

endmodule
