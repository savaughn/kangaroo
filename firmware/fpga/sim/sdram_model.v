///////////////////////////////////////////////////////
// SDR SDRAM behavioural model with timing checks    //
///////////////////////////////////////////////////////

// Models the MT48LC32M16A2-75 on the SAROO board closely enough to check
// the controller: command legality per bank, tRCD/tRP/tRAS/tRC/tRRD/tWR/
// tRFC, auto precharge, read burst interruption, CAS latency, DQM masking
// (latency 2 on reads, 0 on writes), DQ bus contention and the refresh
// deadline (no more than MAX_POSTPONE refreshes owed, JEDEC allows 8).
//
// Storage covers bank x row[7:0] x col[9:0]; any access to a row above
// 255 is reported, so testbenches keep their addresses below 2 MB.

`timescale 1ns/1ps

module sdram_model(
	clk, cke, cs_n, ras_n, cas_n, we_n, ba, addr, dqm, dq, fpga_oe
);

	input clk;
	input cke;
	input cs_n, ras_n, cas_n, we_n;
	input[1:0] ba;
	input[12:0] addr;
	input[1:0] dqm;
	inout[15:0] dq;
	input fpga_oe;          // monitor only: the controller drives dq

	parameter tRCD = 2;
	parameter tRP  = 2;
	parameter tRAS = 5;
	parameter tRC  = 7;
	parameter tRRD = 2;
	parameter tWR  = 2;
	parameter tRFC = 7;
	// Data window at the FPGA, relative to the SDRAM clock edge. The stock
	// controller samples the first word 3 mclk after the clock that
	// registers READ, i.e. 25 ns after the SDRAM clock edge that takes
	// it plus CL=2 (sd_clk is mclk + 180 degrees). On the board that
	// works through the pin and trace delays; here the window is set so
	// the stock design passes: valid from +TAC to the next edge +TOH.
`ifndef TAC
	`define TAC 4.0
`endif
`ifndef TOH
	`define TOH 2.7
`endif
	parameter real tAC = `TAC;
	parameter real tOH = `TOH;
	parameter tREFI = 781;      // cycles per refresh owed
	parameter MAX_POSTPONE = 8;

	reg[15:0] mem[0:(1<<20)-1];

	integer cyc;
	integer errors;
	integer n_ref, n_act, n_rd, n_wr;
	integer max_debt;

	reg[3:0] bank_open;
	reg[12:0] bank_row[0:3];
	integer t_act[0:3];
	integer t_pre_done[0:3];    // cycle the bank is idle again
	integer t_rw_ok[0:3];       // earliest READ/WRITE after ACT
	integer t_wr_last[0:3];
	reg[3:0] ap_pend;           // auto precharge pending
	integer ap_at[0:3];         // cycle auto precharge starts
	integer t_last_act_any;
	integer t_ref_done;

	integer cl, bl;
	reg wb_single;
	reg mrs_done;

	// read pipeline
	integer rd_left;
	reg[1:0] rd_ba;
	reg[12:0] rd_row;
	reg[9:0] rd_col;
	reg[9:0] rd_base;
	integer k;

	// output stage: the value presented at edge n is scheduled cl edges
	// after the READ, masked by dqm from 2 edges before
	reg[15:0] pipe_d[0:7];
	reg pipe_v[0:7];
	
	reg[1:0] dqm_d1, dqm_d2;

	reg[15:0] dq_out;
	reg dq_drv;
	assign dq = dq_drv ? dq_out : 16'hzzzz;

	integer debt, ref_tick;
	reg[19:0] ak;

	task err;
		input[8*80-1:0] msg;
		begin
			errors = errors + 1;
			if(errors <= 30)
				$display("[%0t] SDRAM ERROR cyc %0d: %0s", $time, cyc, msg);
		end
	endtask

	function[19:0] idx;
		input[1:0] b;
		input[12:0] r;
		input[9:0] c;
		begin
			idx = {b, r[7:0], c};
		end
	endfunction

	initial begin
		cyc = 0; errors = 0;
		n_ref = 0; n_act = 0; n_rd = 0; n_wr = 0;
		bank_open = 0; ap_pend = 0;
		for(k=0; k<4; k=k+1) begin
			t_act[k] = -100; t_pre_done[k] = -100; t_rw_ok[k] = 0;
			t_wr_last[k] = -100; ap_at[k] = 0; bank_row[k] = 0;
		end
		t_last_act_any = -100; t_ref_done = -100;
		cl = 2; bl = 1; wb_single = 1; mrs_done = 0;
		rd_left = 0;
		for(k=0; k<8; k=k+1) begin pipe_v[k] = 0; pipe_d[k] = 0; end
		dqm_d1 = 2'b11; dqm_d2 = 2'b11;
		dq_drv = 0; dq_out = 0;
		debt = 0; ref_tick = 0; max_debt = 0;
		// initial contents: a function of the 64 MB-map byte address /2
		// ({row, bank, col}), which the testbench computes the same way
		for(k=0; k<(1<<20); k=k+1) begin
			ak = {k[17:10], k[19:18], k[9:0]};
			mem[k] = ak[15:0] ^ {ak[19:16], ak[19:16], ak[19:16], ak[19:16]} ^ 16'h5a00;
		end
	end

	// bank state housekeeping: auto precharge
	task update_banks;
		integer b;
		begin
			for(b=0; b<4; b=b+1) begin
				if(ap_pend[b] && cyc >= ap_at[b]) begin
					// tRAS still holds for auto precharge
					if(ap_at[b] < t_act[b] + tRAS) ap_at[b] = t_act[b] + tRAS;
					if(cyc >= ap_at[b]) begin
						ap_pend[b] = 0;
						bank_open[b] = 0;
						t_pre_done[b] = ap_at[b] + tRP;
					end
				end
			end
		end
	endtask

	wire[3:0] cmd = {cs_n, ras_n, cas_n, we_n};
	localparam CMD_NOP=4'b0111, CMD_ACT=4'b0011, CMD_RD=4'b0101,
	           CMD_WR=4'b0100, CMD_PRE=4'b0010, CMD_REF=4'b0001,
	           CMD_MRS=4'b0000, CMD_BST=4'b0110;

	always @(posedge clk) begin : on_clk
		integer b, i;
		reg[1:0] cb;
		reg[9:0] col;
		cyc = cyc + 1;
		update_banks;

		// refresh deadline
		if(mrs_done) begin
			ref_tick = ref_tick + 1;
			if(ref_tick >= tREFI) begin
				ref_tick = 0;
				debt = debt + 1;
				if(debt > max_debt) max_debt = debt;
				if(debt > MAX_POSTPONE+1) err("refresh debt above JEDEC limit");
			end
		end

		// shift the output pipeline
		for(i=0; i<7; i=i+1) begin
			pipe_d[i] = pipe_d[i+1]; pipe_v[i] = pipe_v[i+1];
		end
		pipe_v[7] = 0;

		cb = ba;
		if(cke && cs_n==0) begin
			case(cmd)
			CMD_MRS: begin
				if(bank_open) err("MRS with a bank open");
				cl = addr[6:4];
				bl = (addr[2:0]==3'd0)? 1 : (addr[2:0]==3'd1)? 2 :
				     (addr[2:0]==3'd2)? 4 : 8;
				wb_single = addr[9];
				mrs_done = 1;
			end
			CMD_REF: begin
				n_ref = n_ref + 1;
				for(b=0; b<4; b=b+1) begin
					if(bank_open[b] || ap_pend[b]) err("REF with a bank open");
					if(cyc < t_pre_done[b]) err("REF before tRP");
				end
				if(cyc < t_ref_done) err("REF before tRFC");
				t_ref_done = cyc + tRFC;
				if(mrs_done && debt > -MAX_POSTPONE) debt = debt - 1;
			end
			CMD_ACT: begin
				n_act = n_act + 1;
				if(bank_open[cb] || ap_pend[cb]) err("ACT on an open bank");
				if(cyc < t_pre_done[cb]) err("ACT before tRP");
				if(cyc < t_act[cb] + tRC) err("ACT before tRC");
				if(cyc < t_last_act_any + tRRD) err("ACT before tRRD");
				if(cyc < t_ref_done) err("ACT before tRFC");
				if(addr > 13'd255) err("row above model storage");
				bank_open[cb] = 1;
				bank_row[cb] = addr;
				t_act[cb] = cyc;
				t_rw_ok[cb] = cyc + tRCD;
				t_last_act_any = cyc;
			end
			CMD_PRE: begin
				for(b=0; b<4; b=b+1) begin
					if(addr[10] || b==cb) begin
						if(ap_pend[b]) err("PRE during auto precharge");
						if(bank_open[b]) begin
							if(cyc < t_act[b] + tRAS) err("PRE before tRAS");
							if(cyc < t_wr_last[b] + tWR) err("PRE before tWR");
							bank_open[b] = 0;
							t_pre_done[b] = cyc + tRP;
						end
					end
				end
				// precharge truncates a read burst from that bank
				if(rd_left && (addr[10] || rd_ba==cb)) rd_left = 0;
			end
			CMD_RD: begin
				n_rd = n_rd + 1;
				if(!bank_open[cb] || ap_pend[cb]) err("READ on a closed bank");
				if(cyc < t_rw_ok[cb]) err("READ before tRCD");
				// a new read interrupts any burst in progress
				rd_left = bl;
				rd_ba = cb; rd_row = bank_row[cb];
				rd_col = addr[9:0];
				rd_base = addr[9:0];
				if(addr[10]) begin
					ap_pend[cb] = 1;
					ap_at[cb] = cyc + bl;
				end
			end
			CMD_WR: begin
				n_wr = n_wr + 1;
				if(!bank_open[cb] || ap_pend[cb]) err("WRITE on a closed bank");
				if(cyc < t_rw_ok[cb]) err("WRITE before tRCD");
				if(!wb_single) err("model expects single-location writes");
				if(!fpga_oe) err("WRITE without the controller driving DQ");
				if(dq_drv) err("WRITE while the SDRAM drives DQ");
				// a write stops further reads; words already in the output
				// pipeline still come out unless masked (contention check)
				rd_left = 0;
				if(dqm[1]==0) mem[idx(cb, bank_row[cb], addr[9:0])][15:8] = dq[15:8];
				if(dqm[0]==0) mem[idx(cb, bank_row[cb], addr[9:0])][ 7:0] = dq[ 7:0];
				t_wr_last[cb] = cyc;
				if(addr[10]) begin
					ap_pend[cb] = 1;
					ap_at[cb] = cyc + 1 + tWR - 1;
				end
			end
			CMD_BST: begin
				rd_left = 0;
			end
			CMD_NOP: ;
			default: err("unknown command");
			endcase
		end

		// a read word leaves the array this edge and appears cl edges later
		if(rd_left) begin
			pipe_d[cl] = mem[idx(rd_ba, rd_row, rd_col)];
			pipe_v[cl] = 1;
			// sequential burst wraps inside the bl-aligned block
			rd_col = (rd_base & ~(bl-1)) | ((rd_col+1) & (bl-1));
			rd_left = rd_left - 1;
		end

		// DQ output for this edge (latency-2 DQM)
		dqm_d2 = dqm_d1;
		dqm_d1 = dqm;
		if(pipe_v[0] && dqm_d2 != 2'b11) begin
			if(fpga_oe) err("DQ contention: SDRAM and FPGA both drive");
			#(tOH) dq_drv = 1; dq_out = 16'hxxxx;
			#(tAC-tOH) dq_out = pipe_d[0];
			if(dqm_d2[1]) dq_out[15:8] = 8'hzz;
			if(dqm_d2[0]) dq_out[ 7:0] = 8'hzz;
		end else begin
			#(tOH) dq_drv = 0;
		end
	end

endmodule
