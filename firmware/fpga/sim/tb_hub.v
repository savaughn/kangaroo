///////////////////////////////////////////////////////
// Testbench: Saturn A-bus reads against STM32 and   //
// refresh traffic                                   //
///////////////////////////////////////////////////////

// Drives memhub the way SSMaster.v does: the Saturn A-bus at pin level
// through the same CS/RD synchronisers, the STM32 at the st_rd_start /
// st_wr_start level, and a checked SDRAM model behind it.
//
// Saturn cycle model (SCU, ASR0 CS0 = 0x2330, external wait off):
//   RD and the address go out one A-bus clock before CS (tpunix's scope
//   notes, SAROO/doc). CS stays low for NW+1 clocks and the SCU takes the
//   data when CS rises. After CS rises, CS stays high for CS_GAP clocks
//   (1 precharge clock with A0RPC=1, plus the address clock). In back-to-
//   back reads RD stays low the whole time.
//
// The read deadline is the CS rise minus T_OUT (FPGA clock-to-out, the
// data buffer and SCU setup). A read passes when rdata is the expected
// word at the deadline and still at the CS rise.
//
// Write data: the bus holds the complement of the new word (every bit has
// to change, the worst case for a late line) until WDATA_DELAY ns after CS
// falls. WR_TIGHT ends the data 5 ns after CS rises and starts the next
// cycle one A-bus clock earlier (A0WPC=0: no precharge clock after a write).
//
// NWW_ gives writes their own wait count (CS low for NWW+1 clocks).
//
// Defines: STOCK (stock memhub from ../stock), SEED, NOPS, PHASES,
// WDATA_DELAY_NS, WR_TIGHT, NWW_.

`timescale 1ns/1ps

module tb_hub;

`ifndef TAB_NS
	`define TAB_NS 34.92        // 28.636 MHz (26.846 MHz: 37.25)
`endif
`ifndef NW_
	`define NW_ 3
`endif
`ifndef CS_GAP_
	`define CS_GAP_ 2
`endif
`ifndef RD_LEAD_
	`define RD_LEAD_ 1
`endif
	parameter real TAB   = `TAB_NS;
	parameter integer RD_LEAD = `RD_LEAD_;  // RD falls this many clocks before CS
	parameter integer NW = `NW_;
	parameter integer CS_GAP = `CS_GAP_;
	parameter real T_OUT = 12.0;
	parameter integer MCU_IDLE_MAX = 3;
`ifndef WDATA_DELAY_NS
	`define WDATA_DELAY_NS `TAB_NS
`endif
	parameter real WDATA_DELAY = `WDATA_DELAY_NS;
`ifndef NWW_
	`define NWW_ `NW_
`endif
	parameter integer NWW = `NWW_;
`ifdef WR_TIGHT
	parameter integer WR_TIGHT = 1;
`else
	parameter integer WR_TIGHT = 0;
`endif

`ifndef SEED
	`define SEED 1
`endif
`ifndef NOPS
	`define NOPS 20000
`endif

	integer seed;
	initial seed = `SEED;

	// clocks
	reg mclk = 0;
	always #5 mclk = ~mclk;
	wire #5 sdclk = mclk;

	reg nreset = 0;

	// Saturn pins
	reg SS_CS0 = 1;
	reg SS_RD = 1;
	reg SS_WR0 = 1, SS_WR1 = 1;
	reg[23:0] SS_ADDR = 0;
	reg[15:0] SS_DATA = 16'hzzzz;

	///////////////////////////////////////////////////
	// SSMaster front end (CS0 only, FC1 high)       //
	///////////////////////////////////////////////////

	reg sscs_s0=1, sscs_s1=1, sscs_s2=1, sscs_s3=1, sscs_s4=1;
	reg ssrd_s0=1, ssrd_s1=1;
	always @(posedge mclk) begin
		sscs_s0 <= SS_CS0;
		sscs_s1 <= sscs_s0;
		sscs_s2 <= sscs_s1;
		sscs_s3 <= sscs_s2;
		sscs_s4 <= sscs_s3;
		ssrd_s0 <= SS_RD;
		ssrd_s1 <= ssrd_s0;
	end
	wire ss_rd_start = (sscs_s2==1 && sscs_s1==0 && SS_RD==0);
	wire ss_wr_start = (sscs_s4==1 && sscs_s3==0 && (SS_WR0==0 || SS_WR1==0));
	wire ss_ram_cs = ~SS_CS0;
	wire[1:0] ss_mask = {SS_WR0, SS_WR1};
	wire[15:0] ss_ram_din = {SS_DATA[7:0], SS_DATA[15:8]};
	reg[25:0] ss_ram_addr;
	always @(posedge mclk) ss_ram_addr <= {2'b0, SS_ADDR};

	// STM32 side
	reg cs_b = 0, rd_b = 0, wr_b = 0;
	reg[1:0] mask_b = 0;
	reg[25:0] addr_b = 0;
	reg[15:0] wdata_b = 0;
	wire nwait_a, nwait_b;
	wire[15:0] rdata_a, rdata_b;

	// SDRAM
	wire sd_cke, sd_cs, sd_ras, sd_cas, sd_we;
	wire[12:0] sd_addr;
	wire[1:0] sd_ba, sd_dqm;
	wire[15:0] sd_dq;

	wire[11:0] reg_sdram = 12'b11_1100001101;

`ifdef STOCK
	memhub dut(
		nreset, mclk,
		ss_ram_cs, ss_rd_start, ss_wr_start, ss_mask, nwait_a, ss_ram_addr, ss_ram_din, rdata_a,
		cs_b, rd_b, wr_b, mask_b, nwait_b, addr_b, wdata_b, rdata_b,
		sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_addr, sd_ba, sd_dqm, sd_dq,
		1'b0, reg_sdram
	);
	wire fpga_oe = dut._tsd.sd_oe;
	wire[15:0] stat = 0;
`else
	wire[15:0] stat;
	memhub dut(
		nreset, mclk,
		ss_ram_cs, ss_rd_start, ss_wr_start, ss_mask, nwait_a, ss_ram_addr, ss_ram_din, rdata_a,
		cs_b, rd_b, wr_b, mask_b, nwait_b, addr_b, wdata_b, rdata_b,
		sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_addr, sd_ba, sd_dqm, sd_dq,
		1'b0, reg_sdram,
		ssrd_s1, sscs_s1, 1'b0,
		stat
	);
	wire fpga_oe = dut._tsd.sd_oe;
`endif

	sdram_model mem(sdclk, sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_ba, sd_addr, sd_dqm, sd_dq, fpga_oe);

	///////////////////////////////////////////////////
	// reference memory (word index = byte addr/2)   //
	///////////////////////////////////////////////////

	reg[15:0] ref_mem[0:(1<<20)-1];
	integer k;
	// same initial contents as the SDRAM model, so every word differs from
	// its neighbours and latency can be read off the rdata change
	initial for(k=0; k<(1<<20); k=k+1) ref_mem[k] = k[15:0] ^ {k[19:16], k[19:16], k[19:16], k[19:16]} ^ 16'h5a00;

	// MCU write in flight to the Saturn region (coherence phase)
	reg inflight = 0;
	reg[19:0] inflight_idx;
	reg[15:0] inflight_old;

	// Saturn write recently posted (MCU may see old or new)
	reg[19:0] spost_idx;
	reg[15:0] spost_old;
	realtime spost_t = -1e9;

	///////////////////////////////////////////////////
	// statistics                                    //
	///////////////////////////////////////////////////

	integer phase = 0;
	integer a_reads = 0, a_writes = 0, a_fail_time = 0, a_fail_data = 0;
	integer b_ops = 0, b_fail = 0, b_wait_max = 0;
	real    a_lat_max = 0, a_slack_min = 1e9;
	integer lat_hist[0:31];
	integer slow_n = 0;
	initial for(k=0; k<32; k=k+1) lat_hist[k] = 0;

	realtime t_rchange = 0;
	always @(rdata_a) t_rchange = $realtime;

	///////////////////////////////////////////////////
	// Saturn                                        //
	///////////////////////////////////////////////////

	task abus_clk;
		input integer n;
		begin
			#(TAB*n);
		end
	endtask

	task sat_read;
		input[23:0] a;
		input integer keep_rd;
		realtime t_cs, t_dl, t_rdy;
		reg[15:0] exp, got;
		reg ok_alt;
		reg[15:0] alt;
		integer hb;
		begin
			SS_ADDR = a;
			if(RD_LEAD) SS_RD = 0;
			abus_clk(1);
			SS_RD = 0;
			SS_CS0 = 0;
			t_cs = $realtime;
			exp = ref_mem[a[20:1]];
			ok_alt = inflight && inflight_idx==a[20:1];
			alt = inflight_old;
			#((NW+1)*TAB - T_OUT);
			t_dl = $realtime;
			got = rdata_a;
			t_rdy = t_rchange;
			#(T_OUT);
			a_reads = a_reads + 1;
			if(got !== rdata_a) begin
				a_fail_time = a_fail_time + 1;
				if(a_fail_time <= 10)
					$display("[%0t] A read %h: data changed after the deadline (%h -> %h)", $realtime, a, got, rdata_a);
			end else if(got !== exp && got !== ref_mem[a[20:1]] && !(ok_alt && got === alt)) begin
				// neither the word at CS fall nor the word now (a write
				// that overlaps the read may land either side of it)
				// not the expected word at the deadline: late or wrong
				a_fail_data = a_fail_data + 1;
				if(a_fail_data <= 10)
					$display("[%0t] A read %h: got %h want %h (phase %0d)", $realtime, a, got, exp, phase);
			end else begin
				if(t_rdy < t_cs) t_rdy = t_cs;
				if(t_rdy - t_cs > a_lat_max) a_lat_max = t_rdy - t_cs;
				if(t_dl - t_rdy < a_slack_min) a_slack_min = t_dl - t_rdy;
`ifdef SLOW
				if(t_rdy - t_cs > `SLOW && slow_n < 4) begin
					slow_n = slow_n + 1;
					$display("SLOW read %h: CS fall %0t, ready %0t", a, t_cs, t_rdy);
				end
`endif
				hb = $rtoi((t_rdy - t_cs)/10);
				if(hb > 31) hb = 31;
				lat_hist[hb] = lat_hist[hb] + 1;
			end
			SS_CS0 = 1;
			if(!keep_rd) begin
				abus_clk(1);
				SS_RD = 1;
			end
		end
	endtask

	task sat_write;
		input[23:0] a;
		input[15:0] w;          // SDRAM word
		input[1:0] en;          // {hi, lo} byte enables
		reg[15:0] old;
		begin
			SS_RD = 1;
			SS_ADDR = a;
			SS_CS0 = 0;
			SS_WR0 = ~en[1];
			SS_WR1 = ~en[0];
			old = ref_mem[a[20:1]];
			spost_idx = a[20:1];
			spost_old = old;
			spost_t = $realtime;
			if(en[1]) ref_mem[a[20:1]][15:8] = w[15:8];
			if(en[0]) ref_mem[a[20:1]][ 7:0] = w[ 7:0];
			SS_DATA = ~{w[7:0], w[15:8]};
			#(WDATA_DELAY);
			SS_DATA = {w[7:0], w[15:8]};
			#((NWW+1)*TAB - WDATA_DELAY);
			SS_CS0 = 1;
			SS_WR0 = 1; SS_WR1 = 1;
			if(WR_TIGHT) #5; else abus_clk(1);
			SS_DATA = 16'hzzzz;
			a_writes = a_writes + 1;
		end
	endtask

	// mode 0: A region only; mode 1: reads also hit lines the MCU writes
	task saturn_run;
		input integer n;
		input integer mode;
		integer i, r, idle;
		reg is_rd;
		reg[23:0] a;
		reg was_read;
		begin
			a = 0;
			was_read = 0;
			for(i=0; i<n; i=i+1) begin
				r = $urandom(seed) % 100;
				// address: sequential, same line, or random in the A region
				if(r < 40)      a = a + 2;
				else if(r < 50) a = a;
				else            a = {$urandom(seed)} % 24'h100000;
				a[0] = 0;
				idle = (($urandom(seed)%100) < 70) ? 0 : ($urandom(seed)%6);
				is_rd = (($urandom(seed)%100) < 70);
				// shared lines: the Saturn reads 0f0000 (the MCU writes it)
				// and writes 0e0000 (the MCU reads it)
				if(mode==1 && ($urandom(seed)%3)==0)
					a = (is_rd ? 24'h0f0000 : 24'h0e0000) + (($urandom(seed)%64)*2);
				// only the MCU writes 0f0000-0f007f (two writers to one
				// word have no defined order in this testbench)
				if(!is_rd && a >= 24'h0f0000 && a < 24'h0f0080)
					a = a - 24'h0f0000;

				if(is_rd) begin
					if(!was_read || idle) begin
						SS_RD = 1;
						abus_clk(idle + CS_GAP - ((was_read || WR_TIGHT) ? 1 : 0));
					end else begin
						// back-to-back: RD stays low, CS high CS_GAP clocks
						abus_clk(CS_GAP - 1);
					end
					sat_read(a, 1);
					was_read = 1;
				end else begin
					SS_RD = 1;
					abus_clk(idle + CS_GAP);
					sat_write(a, $urandom(seed), (($urandom(seed)%4)==0) ? (1+($urandom(seed)%2)) : 2'b11);
					was_read = 0;
				end
			end
			SS_RD = 1;
			abus_clk(4);
		end
	endtask

	///////////////////////////////////////////////////
	// STM32                                         //
	///////////////////////////////////////////////////

	task mcu_op;
		input[25:0] a;
		input we;
		input[15:0] w;
		input[1:0] m;           // dqm-style mask (1 = byte kept)
		input integer region;   // 0: own region, 1: Saturn region
		integer waited;
		reg[15:0] exp, old, exp2;
		reg may_old, may_mid;
		realtime t_op;
		begin
			@(posedge mclk);
			t_op = $realtime;
			addr_b <= a;
			wdata_b <= w;
			mask_b <= m;
			cs_b <= 1;
			if(we) wr_b <= 1; else rd_b <= 1;
			exp = ref_mem[a[20:1]];
			may_old = (region==1) && ($realtime - spost_t < 400) && spost_idx==a[20:1];
			old = spost_old;
			if(we) begin
				if(region==1) begin
					inflight = 1;
					inflight_idx = a[20:1];
					inflight_old = ref_mem[a[20:1]];
				end
			end
			@(posedge mclk);
			rd_b <= 0; wr_b <= 0;
			@(posedge mclk);
			waited = 2;
			while(nwait_b==0) begin
				@(posedge mclk);
				waited = waited + 1;
			end
			if(waited > b_wait_max) b_wait_max = waited;
			#1;
			exp2 = ref_mem[a[20:1]];
			// the Saturn wrote this word again while the read waited: the
			// word before that write is a value the SDRAM really held
			may_mid = (region==1) && spost_idx==a[20:1] && spost_t > t_op;
			if(we) begin
				if(m[1]==0) ref_mem[a[20:1]][15:8] = w[15:8];
				if(m[0]==0) ref_mem[a[20:1]][ 7:0] = w[ 7:0];
				inflight = 0;
			end else if(rdata_b !== exp && rdata_b !== exp2 && !(may_old && rdata_b === old)
			            && !(may_mid && rdata_b === spost_old)) begin
				b_fail = b_fail + 1;
				if(b_fail <= 10)
					$display("[%0t] B read %h: got %h want %h (phase %0d)", $realtime, a, rdata_b, exp, phase);
			end
			cs_b <= 0;
			b_ops = b_ops + 1;
		end
	endtask

	reg mcu_on = 0;
	integer mcu_mode = 0;

	initial begin : mcu
		reg[25:0] a;
		integer r;
		forever begin
			if(!mcu_on) begin
				@(posedge mclk);
			end else begin
				r = $urandom(seed) % 100;
				if(mcu_mode==1 && r < 30) begin
					// write into the lines the Saturn keeps reading
					a = 26'h0f0000 + (($urandom(seed)%64)*2);
					mcu_op(a, 1, $urandom(seed), (($urandom(seed)%4)==0) ? (1+($urandom(seed)%2)) : 2'b00, 1);
				end else if(mcu_mode==1 && r < 45) begin
					a = 26'h0e0000 + (($urandom(seed)%64)*2);
					mcu_op(a, 0, 0, 0, 1);
				end else begin
					// own region, random rows: bank conflicts with the Saturn
					a = 26'h100000 + ({$urandom(seed)} % 26'h100000);
					a[0] = 0;
					mcu_op(a, (($urandom(seed)%100) < 40), $urandom(seed),
					       (($urandom(seed)%5)==0) ? (1+($urandom(seed)%2)) : 2'b00, 0);
				end
				repeat($urandom(seed) % (MCU_IDLE_MAX+1)) @(posedge mclk);
			end
		end
	end

	///////////////////////////////////////////////////
	// run                                           //
	///////////////////////////////////////////////////

	task report;
		integer i;
		begin
			$display("phase %0d: A reads %0d writes %0d | late/changed %0d wrong %0d | max CS->data %0.1f ns, min slack %0.1f ns (deadline %0.1f ns after CS)",
				phase, a_reads, a_writes, a_fail_time, a_fail_data, a_lat_max, a_slack_min, (NW+1)*TAB - T_OUT);
			$display("         B ops %0d fail %0d max wait %0d clk | SDRAM errors %0d, REF %0d, max refresh debt %0d | stat %h",
				b_ops, b_fail, b_wait_max, mem.errors, mem.n_ref, mem.max_debt, stat);
			$write("         CS->data histogram (10 ns bins):");
			for(i=0; i<32; i=i+1) if(lat_hist[i]) $write(" %0d:%0d", i*10, lat_hist[i]);
			$write("\n");
		end
	endtask

	task clear_stats;
		begin
			a_reads = 0; a_writes = 0; a_fail_time = 0; a_fail_data = 0;
			b_ops = 0; b_fail = 0; b_wait_max = 0;
			a_lat_max = 0; a_slack_min = 1e9;
			for(k=0; k<32; k=k+1) lat_hist[k] = 0;
		end
	endtask

	integer total_fail;

	initial begin
		$display("tb_hub: %s, seed %0d, TAB %0.2f ns, NW %0d, CS_GAP %0d, write data %0.1f ns after CS%s",
`ifdef STOCK
			"stock",
`else
			"new",
`endif
			`SEED, TAB, NW, CS_GAP, WDATA_DELAY, WR_TIGHT ? ", tight writes" : "");
		if(NWW != NW) $display("        writes: NW %0d", NWW);
		#100 nreset = 1;
		// power-up: tPOR is 200 us
		#210000;

		// phase 1: Saturn alone
		phase = 1;
		saturn_run(`NOPS/4, 0);
		report; total_fail = a_fail_time + a_fail_data + b_fail;
		clear_stats;

		// phase 2: Saturn against continuous STM32 traffic and refresh
		phase = 2;
		mcu_mode = 0; mcu_on = 1;
		saturn_run(`NOPS, 0);
		mcu_on = 0;
		#2000;
		report; total_fail = total_fail + a_fail_time + a_fail_data + b_fail;
		clear_stats;

		// phase 3: both buses writing lines the other reads
		phase = 3;
		mcu_mode = 1; mcu_on = 1;
		saturn_run(`NOPS/2, 1);
		mcu_on = 0;
		#2000;
		report; total_fail = total_fail + a_fail_time + a_fail_data + b_fail;

		// phase 4: STM32 alone for a while (refresh batching, no A-bus)
		phase = 4;
		clear_stats;
		mcu_mode = 0; mcu_on = 1;
		#200000;
		mcu_on = 0;
		#2000;
		report; total_fail = total_fail + b_fail;

		$display("RESULT %s: %0d failures, %0d SDRAM errors",
			(total_fail==0 && mem.errors==0) ? "PASS" : "FAIL", total_fail, mem.errors);
		$finish;
	end

endmodule
