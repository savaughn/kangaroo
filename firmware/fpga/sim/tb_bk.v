///////////////////////////////////////////////////////
// Testbench: backup RAM cart window on CS1          //
///////////////////////////////////////////////////////

// Drives the whole SSMaster top (rtl/SSMaster.v, with sim/stubs.v for the PLL
// and the CDC FIFO) at pin level: the Saturn A-bus (CS0, CS1, CS2 register
// writes) and the STM32 FSMC (ALE, address/data multiplexed), with the SDRAM
// model behind it. The contract is firmware/fpga/SAVES.md "Verified contract".
//
// Expected values come from a reference memory kept by the bench (ref_mem,
// one word per SDRAM word) and from the mapping written out here, not from
// the RTL: card byte k lives in SDRAM byte 0x100000 + 2k + 1, i.e. the high
// byte of word 0x80000 + k. At the end every SDRAM word is compared with
// ref_mem through the model's back door.
//
// Defines: SEED, NRAND (random phase length).

`timescale 1ns/1ps

module tb_bk;

`ifndef SEED
	`define SEED 1
`endif
`ifndef NRAND
	`define NRAND 3000
`endif
	parameter real TAB = 34.92;     // 28.636 MHz A-bus clock
	parameter integer NW = 3;       // CS low for NW+1 clocks (ASR0 CS0 = 0x2330)
	parameter integer CS_GAP = 2;
	parameter real T_OUT = 12.0;
`ifndef WDATA_DELAY_NS
	`define WDATA_DELAY_NS 34.92
`endif
	// On CS0 and CS1 the bus holds the complement of the new word until this
	// long after CS. Register writes (CS2) are latched in the wr clock, as
	// stock does, so they always get their data after one A-bus clock.
	parameter real WDATA_DELAY = `WDATA_DELAY_NS;

	integer seed;
	initial seed = `SEED;

	reg clk = 0;
	always #5 clk = ~clk;           // 100 MHz into the PLL stub = mclk

	reg nreset = 0;

	// Saturn pins
	reg SS_CS0 = 1, SS_CS1 = 1, SS_CS2 = 1;
	reg SS_RD = 1, SS_WR0 = 1, SS_WR1 = 1;
	reg[23:0] SS_ADDR = 0;
	reg[15:0] ss_drv = 16'hzzzz;
	wire[15:0] SS_DATA = ss_drv;
	wire SS_WAIT;

	// STM32 pins
	reg ST_ALE = 0, ST_CS = 1, ST_RD = 1, ST_WR = 1, ST_BL0 = 1, ST_BL1 = 1;
	reg[7:0] ST_ADDR = 0;
	reg[15:0] st_drv = 16'hzzzz;
	wire[15:0] ST_AD = st_drv;
	wire ST_WAIT;

	// SDRAM
	wire sd_cke, sd_clk, sd_cs, sd_we, sd_cas, sd_ras;
	wire[12:0] sd_addr;
	wire[1:0] sd_ba, sd_dqm;
	wire[15:0] sd_dq;

	// ST_WAIT's mask must still be on when bus B's nwait falls, or routing skew
	// between the two can pulse ST_WAIT high (seen on the cart: stale reads, lost
	// writes).
	integer wait_hazards = 0;
	always @(negedge dut._mh.busb.nwait)
		if(dut.ale_hold!==1'b1)
			wait_hazards = wait_hazards + 1;

	SSMaster dut(
		.CLK_50M(clk),
		.SD_CKE(sd_cke), .SD_CLK(sd_clk), .SD_CS(sd_cs), .SD_WE(sd_we), .SD_CAS(sd_cas),
		.SD_RAS(sd_ras), .SD_ADDR(sd_addr), .SD_BA(sd_ba), .SD_DQM(sd_dqm), .SD_DQ(sd_dq),
		.PSRAM_CS(),
		.SS_MCLK(1'b0), .SS_RST(1'b1),
		.SS_SCLK(1'b0), .SS_SSEL(), .SS_BCK(), .SS_LRCK(), .SS_SD(),
		.SS_FC0(1'b0), .SS_FC1(1'b1), .SS_TIM0(1'b0), .SS_TIM1(1'b0), .SS_TIM2(1'b0), .SS_AAS(1'b1),
		.SS_ADDR(SS_ADDR), .SS_DATA(SS_DATA), .SS_CS0(SS_CS0), .SS_CS1(SS_CS1), .SS_CS2(SS_CS2),
		.SS_RD(SS_RD), .SS_WR0(SS_WR0), .SS_WR1(SS_WR1), .SS_WAIT(SS_WAIT), .SS_IRQ(),
		.SS_DATA_OE(), .SS_DATA_DIR(), .SS_OUTEN(),
		.ST_CLK(1'b0), .ST_AD(ST_AD), .ST_ADDR(ST_ADDR), .ST_CS(ST_CS), .ST_RD(ST_RD), .ST_WR(ST_WR),
		.ST_BL0(ST_BL0), .ST_BL1(ST_BL1), .ST_ALE(ST_ALE), .ST_WAIT(ST_WAIT),
		.ST_GPIO0(nreset), .ST_GPIO2(), .ST_GPIO3(1'b0),
		.ST_MCLK(1'b0), .ST_BCK(1'b0), .ST_LRCK(1'b0), .ST_SDO(1'b0),
		.LED0(), .LED1(),
		.EPCS_CS(), .EPCS_CLK(), .EPCS_DI(), .EPCS_DO(1'b0)
	);

	sdram_model mem(sd_clk, sd_cke, sd_cs, sd_ras, sd_cas, sd_we, sd_ba, sd_addr, sd_dqm, sd_dq,
	                dut._mh._tsd.sd_oe);

	///////////////////////////////////////////////////
	// reference memory and back door                //
	///////////////////////////////////////////////////

	reg[15:0] ref_mem[0:(1<<20)-1];     // word index = SDRAM byte address / 2
	integer k;
	initial for(k=0; k<(1<<20); k=k+1)
		ref_mem[k] = k[15:0] ^ {k[19:16], k[19:16], k[19:16], k[19:16]} ^ 16'h5a00;

	// the model stores {bank, row[7:0], col} for word {row, bank, col}
	function[19:0] mi;
		input[19:0] w;
		mi = {w[11:10], w[19:12], w[9:0]};
	endfunction

	function[15:0] bd;          // SDRAM word w as the model holds it
		input[19:0] w;
		bd = mem.mem[mi(w)];
	endfunction

	// card byte k (as the Saturn sees it at 0x04000000 + 2k + 1)
	function[19:0] cw;          // its SDRAM word
		input[18:0] kk;
		cw = 20'h80000 + kk;
	endfunction

	///////////////////////////////////////////////////
	// checking                                      //
	///////////////////////////////////////////////////

	integer n_chk = 0, n_fail = 0;
	integer lastop = 0;
	task check;
		input ok;
		input[8*48:1] what;
		input[31:0] got;
		input[31:0] want;
		begin
			n_chk = n_chk + 1;
			if(!ok) begin
				n_fail = n_fail + 1;
				if(n_fail <= 40)
					$display("[%0t] FAIL %0s: got %h want %h (prev op %0d)", $realtime, what, got, want, lastop);
			end
		end
	endtask

	task checkeq;
		input[8*48:1] what;
		input[31:0] got;
		input[31:0] want;
		check(got === want, what, got, want);
	endtask

	///////////////////////////////////////////////////
	// Saturn                                        //
	///////////////////////////////////////////////////

	task abus_clk;
		input integer n;
		#(TAB*n);
	endtask

	integer wait_low_reads = 0;     // reads where SS_WAIT was seen low
	integer wait_high_always = 0;   // reads where it never was (disabled CS1)
	integer cs1_reads = 0;

	// cs: 0, 1 or 2 (CS2 register space). A read gives back the word the
	// bench expects at the deadline (CS fall + (NW+1) clocks - T_OUT), the
	// same word when WAIT first goes high, and the same word at CS rise.
	task sat_rd;
		input integer cs;
		input[23:0] a;
		input[15:0] exp;
		input[8*48:1] what;
		realtime t_cs, t_rel;
		reg low, got_rel, rel_ok;
		reg[15:0] got, rel, last;
		begin
			abus_clk(CS_GAP);
			SS_ADDR = a;
			SS_RD = 0;
			abus_clk(1);
			SS_CS0 = (cs!=0); SS_CS1 = (cs!=1); SS_CS2 = (cs!=2);
			t_cs = $realtime;
			low = 0; got_rel = 0; rel = 0; rel_ok = 1;
			while($realtime - t_cs < (NW+1)*TAB - T_OUT) begin
				#1;
				if(SS_WAIT === 1'b0) low = 1;
				// a master that honours WAIT takes the data when it goes
				// high again: five clocks in, the request has been seen
				if($realtime - t_cs > 50 && SS_WAIT === 1'b1 && !got_rel) begin
					got_rel = 1;
					rel = SS_DATA;
				end
			end
			got = SS_DATA;
			last = got;
			#(T_OUT);
			checkeq(what, got, exp);
			if(got_rel) check(rel === exp, "data when WAIT released", rel, exp);
			check(SS_DATA === got, "data stable to CS rise", SS_DATA, got);
			check(SS_WAIT === 1'b1, "WAIT released by the deadline", SS_WAIT, 1);
			if(cs==1) begin
				cs1_reads = cs1_reads + 1;
				if(low) wait_low_reads = wait_low_reads + 1; else wait_high_always = wait_high_always + 1;
			end
			SS_CS0 = 1; SS_CS1 = 1; SS_CS2 = 1;
			abus_clk(1);
			SS_RD = 1;
		end
	endtask

	// strobes en0 -> SS_WR0 (D7-D0 here), en1 -> SS_WR1
	task sat_wr;
		input integer cs;
		input[23:0] a;
		input[15:0] d;          // as on the bus: {D15-D8, D7-D0}
		input en0;
		input en1;
		begin
			abus_clk(CS_GAP);
			SS_RD = 1;
			SS_ADDR = a;
			SS_CS0 = (cs!=0); SS_CS1 = (cs!=1); SS_CS2 = (cs!=2);
			SS_WR0 = ~en0;
			SS_WR1 = ~en1;
			ss_drv = ~d;
			#((cs==2) ? TAB : WDATA_DELAY);
			ss_drv = d;
			#((NW+1)*TAB - ((cs==2) ? TAB : WDATA_DELAY));
			SS_CS0 = 1; SS_CS1 = 1; SS_CS2 = 1;
			SS_WR0 = 1; SS_WR1 = 1;
			abus_clk(1);
			ss_drv = 16'hzzzz;
		end
	endtask

	// SDRAM word as the Saturn reads it on CS0 / CS1
	function[15:0] cs0_word;
		input[19:0] w;
		cs0_word = {ref_mem[w][7:0], ref_mem[w][15:8]};
	endfunction
	function[15:0] cs1_word;
		input[19:0] w;
		cs1_word = {8'hff, ref_mem[w][15:8]};
	endfunction

	// CS0 access with the bench's reference update (WR0 = SDRAM high byte)
	task cs0_write;
		input[23:0] a;
		input[15:0] d;
		input en0, en1;
		reg[19:0] w;
		begin
			w = a[20:1];
			if(en0) ref_mem[w][15:8] = d[7:0];
			if(en1) ref_mem[w][ 7:0] = d[15:8];
			sat_wr(0, a, d, en0, en1);
		end
	endtask

	integer n_bkw = 0;              // backup writes that must be stored
	// one card byte through the backup window, odd strobe, junk in D15-D8
	task bk_write;
		input[23:0] a;          // 0x04xxxxxx offset within CS1 (a[0] ignored)
		input[7:0] b;
		reg[19:0] w;
		begin
			w = 20'h80000 + a[19:1];
			ref_mem[w][15:8] = b;
			n_bkw = n_bkw + 1;
			sat_wr(1, a | 24'h1, {8'h5a ^ b, b}, 1'b1, 1'b0);
		end
	endtask

	task bk_read;
		input[23:0] a;
		input[8*48:1] what;
		reg[19:0] w;
		begin
			w = 20'h80000 + a[19:1];
			sat_rd(1, a, cs1_word(w), what);
		end
	endtask

	// write SS_CTRL through the CS2 register window (0x25807004)
	task set_ctrl;
		input[15:0] v;
		begin
			sat_wr(2, 24'h007004, v, 1'b1, 1'b1);
			abus_clk(4);
		end
	endtask

	///////////////////////////////////////////////////
	// STM32 FSMC                                    //
	///////////////////////////////////////////////////

	// ram: SDRAM byte address a (even); !ram: FPGA register at byte offset a.
	// bl: byte lanes written, {hi, lo} active high. Returns the word read.
	reg[15:0] mcu_q;
	task mcu_xfer;
		input ram;
		input[23:0] a;
		input we;
		input[15:0] d;
		input[1:0] bl;
		begin
			#10;
			ST_CS = 0;
			ST_ADDR = ram ? {1'b1, a[23:17]} : 8'h00;
			st_drv = ram ? a[16:1] : {9'b0, a[7:1]};
			ST_BL0 = ~bl[0]; ST_BL1 = ~bl[1];
			#10;
			ST_ALE = 1;
			#4;
			ST_ALE = 0;
			#1;
			if(we) begin
				ST_WR = 0;
				st_drv = d;
			end else begin
				ST_WR = 1;
				st_drv = 16'hzzzz;
				ST_RD = 0;
			end
			#3;
			while(ST_WAIT !== 1'b1) #2;
			#14;
			if(!we) mcu_q = ST_AD;
			ST_RD = 1; ST_WR = 1;
			ST_CS = 1;
			st_drv = 16'hzzzz;
			ST_BL0 = 1; ST_BL1 = 1;
			#10;
		end
	endtask

	task mcu_read;
		input[23:0] a;
		input[8*48:1] what;
		input[15:0] exp;
		begin
			mcu_xfer(1, a, 0, 0, 0);
			checkeq(what, mcu_q, exp);
		end
	endtask

	task mcu_wr;                // word write with lane enables
		input[23:0] a;
		input[15:0] d;
		input[1:0] bl;
		reg[19:0] w;
		begin
			w = a[20:1];
			if(bl[1]) ref_mem[w][15:8] = d[15:8];
			if(bl[0]) ref_mem[w][ 7:0] = d[ 7:0];
			mcu_xfer(1, a, 1, d, bl);
		end
	endtask

	task reg_read;
		input[7:0] off;
		input[8*48:1] what;
		input[15:0] exp;
		begin
			mcu_xfer(0, {16'b0, off}, 0, 0, 0);
			checkeq(what, mcu_q, exp);
		end
	endtask

	// concurrent STM32 traffic for the random phase: its own words,
	// SDRAM bytes 0x1E0000-0x1FFFFF
	reg mcu_on = 0;
	integer mcu_ops = 0;
	initial begin : mcu
		reg[23:0] a;
		reg[19:0] w;
		reg[15:0] d;
		reg[1:0] bl;
		forever begin
			if(!mcu_on) #20;
			else begin
				a = 24'h1e0000 + (({$urandom(seed)} % 16'h8000) << 1);
				w = a[20:1];
				if(($urandom(seed)%100) < 50) begin
					d = $urandom(seed);
					bl = (($urandom(seed)%4)==0) ? (1+($urandom(seed)%2)) : 2'b11;
					mcu_wr(a, d, bl);
				end else begin
					mcu_xfer(1, a, 0, 0, 0);
					check(mcu_q === ref_mem[w], "MCU read (random phase)", mcu_q, ref_mem[w]);
				end
				mcu_ops = mcu_ops + 1;
				#($urandom(seed) % 60);
			end
		end
	end

	///////////////////////////////////////////////////
	// tests                                         //
	///////////////////////////////////////////////////

	integer i, r;
	reg[23:0] a;
	reg[7:0] b;
	reg[15:0] w16;
	reg[18:0] kk;
	reg[15:0] save_lo;
	integer ncs0, ncs1;

	task all_words_match;
		integer j, bad;
		begin
			bad = 0;
			for(j=0; j<(1<<20); j=j+1)
				if(bd(j) !== ref_mem[j]) begin
					bad = bad + 1;
					if(bad <= 5) $display("  SDRAM word %h: model %h, ref %h", j, bd(j), ref_mem[j]);
				end
			check(bad==0, "SDRAM matches the reference", bad, 0);
		end
	endtask

	initial begin
		$display("tb_bk: SEED %0d, NRAND %0d", `SEED, `NRAND);
		#100 nreset = 1;
		#210000;                    // SDRAM power-up

		//-------------------------------------------------
		// 0. reset state: no backup written, counter 0
		//-------------------------------------------------
		reg_read(8'h30, "dirty after reset", 16'h0000);
		reg_read(8'h32, "write counter after reset", 16'h0000);
		reg_read(8'h14, "SS_CTRL after reset", 16'h0300);

		//-------------------------------------------------
		// 1. bit 14 clear: CS1 as before this change
		//-------------------------------------------------
		sat_rd(1, 24'hfffffe, 16'hffff, "off: ID word");
		sat_rd(1, 24'h000001, 16'hffff, "off: window read");
		sat_rd(1, 24'hf00001, 16'hffff, "off: 0x04F00001");
		set_ctrl(16'h2300);         // RAM cart 1 MB
		sat_rd(1, 24'hfffffe, 16'hff5a, "1M: ID");
		sat_rd(1, 24'hff0001, 16'hff5a, "1M: ID at 0x04FF0001");
		sat_rd(1, 24'h000001, 16'hffff, "1M: window read");
		set_ctrl(16'h3300);         // RAM cart 4 MB
		sat_rd(1, 24'hfffffe, 16'hff5c, "4M: ID");
		sat_rd(1, 24'h000001, 16'hffff, "4M: window read");
		set_ctrl(16'h1300);         // ROM cart
		sat_rd(1, 24'hfffffe, 16'hffff, "ROM: ID word");
		// bit 14 with a RAM/ROM cart selected: exclusive, CS1 as for the cart
		set_ctrl(16'h6300);
		sat_rd(1, 24'hfffffe, 16'hff5a, "1M+bit14: ID");
		sat_rd(1, 24'h000001, 16'hffff, "1M+bit14: window read");
		set_ctrl(16'h7300);
		sat_rd(1, 24'hfffffe, 16'hff5c, "4M+bit14: ID");
		set_ctrl(16'h5300);
		sat_rd(1, 24'hfffffe, 16'hffff, "ROM+bit14: ID word");
		// writes to CS1 go nowhere in all of these
		save_lo = bd(20'h80000);
		sat_wr(1, 24'h000001, 16'h5aa5, 1'b1, 1'b1);
		sat_wr(1, 24'h000000, 16'h5aa5, 1'b1, 1'b1);
		set_ctrl(16'h0300);
		sat_wr(1, 24'h000001, 16'h5aa5, 1'b1, 1'b1);
		abus_clk(30);
		checkeq("off: CS1 write not stored", bd(20'h80000), save_lo);
		checkeq("off: wait never asserted", wait_high_always, cs1_reads);
		reg_read(8'h30, "off: dirty stays 0", 16'h0000);
		reg_read(8'h32, "off: counter stays 0", 16'h0000);

		//-------------------------------------------------
		// 2. enable the backup cart
		//-------------------------------------------------
		set_ctrl(16'h4300);
		reg_read(8'h14, "SS_CTRL after enable", 16'h4300);
		wait_low_reads = 0; wait_high_always = 0; cs1_reads = 0;

		// ID: the word at 0x04FFFFFE, by byte address either way
		sat_rd(1, 24'hfffffe, 16'h0021, "ID word 0x04FFFFFE");
		sat_rd(1, 24'hffffff, 16'h0021, "ID word 0x04FFFFFF");
		sat_rd(1, 24'hfffffe, 16'h0021, "ID repeated");

		// window reads of untouched card bytes: 0xFF high, SDRAM byte low
		for(i=0; i<12; i=i+1) begin
			kk = (i==0)? 19'h0 : (i==1)? 19'h1 : (i==2)? 19'h7ffff : (i==3)? 19'h7fffe : ({$urandom(seed)} % 32'h80000);
			bk_read({4'h0, kk, 1'b1} & 24'h0fffff, "untouched card byte");
		end

		// write then read, first byte, last byte, assorted
		save_lo = bd(20'h80000);
		bk_write(24'h000001, 8'hc3);
		abus_clk(30);
		w16 = bd(20'h80000);
		checkeq("first byte: SDRAM high byte", w16[15:8], 8'hc3);
		checkeq("first byte: SDRAM low byte untouched", w16[7:0], save_lo[7:0]);
		bk_read(24'h000001, "first byte read back");
		bk_read(24'h000000, "first byte read at even address");

		bk_write(24'h0fffff, 8'h3c);    // card byte 0x7FFFF
		bk_read(24'h0fffff, "last byte read back");
		abus_clk(30);
		w16 = bd(20'hfffff);
		checkeq("last byte: SDRAM word 0xFFFFF high", w16[15:8], 8'h3c);
		bk_read(24'h0ffffe, "last byte at even address");
		bk_write(24'h0ffffd, 8'h99);    // card byte 0x7FFFE
		bk_read(24'h0ffffd, "card byte 0x7FFFE");
		bk_read(24'h0fffff, "last byte unchanged");

		for(i=0; i<64; i=i+1) begin
			kk = {$urandom(seed)} % 32'h80000;
			b = $urandom(seed);
			bk_write({4'h0, kk, 1'b1}, b);
			bk_read({4'h0, kk, 1'b1}, "random byte read back");
			bk_read({4'h0, kk, 1'b1}, "random byte read twice");
		end

		// sequence of neighbours: no byte bleeds into the next
		for(i=0; i<8; i=i+1) bk_write(24'h000101 + 2*i, 8'h10 + i);
		for(i=0; i<8; i=i+1) bk_read(24'h000101 + 2*i, "neighbour bytes");

		// mirror every 1 MiB
		bk_write(24'h10000b, 8'ha7);                // via the second MiB: card byte 5
		bk_read(24'h00000b, "mirror: base MiB");
		bk_read(24'h50000b, "mirror: 0x0450000B");
		bk_read(24'he0000b, "mirror: 0x04E0000B");
		bk_write(24'hf0000d, 8'h5e);                // card byte 6 via 0x04F0000D
		bk_read(24'h00000d, "mirror: written high, read base");
		bk_read(24'h30000d, "mirror: 0x0430000D");
		bk_read(24'h1fffff, "mirror: last byte via 0x041FFFFF");
		bk_read(24'hefffff, "mirror: last byte via 0x04EFFFFF");

		// wait: a fresh line (cold cache) has to be waited for on CS1
		check(wait_low_reads > 0, "WAIT asserted on CS1 reads", wait_low_reads, 1);

		//-------------------------------------------------
		// 3. even-address writes are dropped
		//-------------------------------------------------
		for(i=0; i<4; i=i+1) begin
			a = (i==0)? 24'h000010 : (i==1)? 24'h0ffffe : (i==2)? 24'h7ffffe : 24'hf00002;
			save_lo = bd(20'h80000 + a[19:1]);
			sat_wr(1, a, 16'hd9e8, 1'b0, 1'b1);     // D15-D8 strobe only
			abus_clk(30);
			checkeq("even write: SDRAM word unchanged", bd(20'h80000 + a[19:1]), save_lo);
			bk_read(a | 24'h1, "even write: card byte unchanged");
		end

		//-------------------------------------------------
		// 4. dirty tracking
		//-------------------------------------------------
		reg_read(8'h30, "dirty set by backup writes", 16'h0001);
		reg_read(8'h32, "counter counts stored writes", n_bkw[15:0]);
		reg_read(8'h30, "dirty read does not clear", 16'h0001);
		mcu_xfer(0, 24'h30, 1, 16'hfffe, 2'b11);    // bit 0 = 0: no clear
		reg_read(8'h30, "write of 0 does not clear", 16'h0001);
		mcu_xfer(0, 24'h30, 1, 16'h0001, 2'b11);
		reg_read(8'h30, "dirty cleared", 16'h0000);
		reg_read(8'h32, "counter survives the clear", n_bkw[15:0]);
		// no new write: stays clear. reads, CS0 and even writes don't set it
		bk_read(24'h000001, "read after clear");
		cs0_write(24'h000400, 16'h1234, 1'b1, 1'b1);
		sat_wr(1, 24'h000020, 16'h7777, 1'b0, 1'b1);
		sat_rd(0, 24'h000400, cs0_word(20'h200), "CS0 read back");
		abus_clk(20);
		reg_read(8'h30, "CS0/read/even write leave dirty clear", 16'h0000);
		reg_read(8'h32, "counter unmoved", n_bkw[15:0]);
		// an MCU write to the card is not a Saturn write
		mcu_wr(24'h100202, 16'hab00, 2'b10);
		reg_read(8'h30, "MCU write leaves dirty clear", 16'h0000);
		reg_read(8'h32, "MCU write leaves counter", n_bkw[15:0]);
		bk_write(24'h000041, 8'h42);
		abus_clk(20);
		reg_read(8'h30, "dirty set again", 16'h0001);
		reg_read(8'h32, "counter +1", n_bkw[15:0]);
		bk_write(24'h000041, 8'h42);                // same value still counts
		reg_read(8'h32, "same value counts", n_bkw[15:0]);

		//-------------------------------------------------
		// 5. MCU and Saturn on the same byte
		//-------------------------------------------------
		// Saturn writes, MCU reads: card byte 0x20 = SDRAM word 0x80020
		bk_write(24'h000041, 8'h6b);
		abus_clk(30);
		mcu_read(24'h100040, "MCU sees Saturn write", ref_mem[20'h80020]);
		// MCU writes the byte (high lane only), Saturn reads it
		mcu_wr(24'h100040, 16'h9100, 2'b10);
		bk_read(24'h000041, "Saturn sees MCU write");
		// MCU rewrites after the Saturn has it cached; the Saturn then
		// writes again and the MCU sees the new value, low byte untouched
		mcu_wr(24'h100040, 16'h2200, 2'b10);
		bk_read(24'h000041, "Saturn sees second MCU write");
		bk_write(24'h000041, 8'h77);
		abus_clk(30);
		mcu_read(24'h100040, "MCU sees second Saturn write", ref_mem[20'h80020]);
		// MCU fills a card byte with the low lane too; Saturn still returns 0xFF high
		mcu_wr(24'h100060, 16'h4d5e, 2'b11);
		bk_read(24'h000061, "high byte 0xFF, MCU low lane ignored");
		// MCU image walk: odd bytes of SDRAM are card bytes
		for(i=0; i<8; i=i+1) mcu_wr(24'h100100 + 2*i, {8'h30+i[7:0], 8'h00}, 2'b10);
		for(i=0; i<8; i=i+1) bk_read(24'h000101 + 2*i, "Saturn sees MCU-written block");

		//-------------------------------------------------
		// 6. random mix: CS1, CS0 and the MCU together
		//-------------------------------------------------
		reg_read(8'h32, "counter before random phase", n_bkw[15:0]);
		ncs0 = 0; ncs1 = 0;
`ifndef NOMCU
		mcu_on = 1;
`endif
		for(i=0; i<`NRAND; i=i+1) begin
			r = $urandom(seed) % 100;
			if(r < 40) begin
				// backup read, outside the MCU's words (card byte < 0x70000)
				kk = {$urandom(seed)} % 32'h70000;
				a = {4'h0, kk, 1'b1};
				if(($urandom(seed)%8)==0) a = a | (24'h100000 * ($urandom(seed)%16));
				a[0] = $urandom(seed);
				bk_read(a, "random backup read");
				lastop = 1;
				ncs1 = ncs1 + 1;
			end else if(r < 60) begin
				kk = {$urandom(seed)} % 32'h70000;
				a = {4'h0, kk, 1'b1};
				bk_write(a | (24'h100000 * ($urandom(seed)%16)), $urandom(seed));
				lastop = 2;
				ncs1 = ncs1 + 1;
			end else if(r < 80) begin
				a = ({$urandom(seed)} % 24'h1e0000) & 24'hfffffe;
				sat_rd(0, a, cs0_word(a[20:1]), "random CS0 read");
				lastop = 3;
				ncs0 = ncs0 + 1;
			end else begin
				a = ({$urandom(seed)} % 24'h1e0000) & 24'hfffffe;
				cs0_write(a, $urandom(seed), (($urandom(seed)%3)!=0), (($urandom(seed)%3)!=0));
				lastop = 4;
				ncs0 = ncs0 + 1;
			end
		end
		mcu_on = 0;
		#2000;
		$display("random phase: %0d CS1 ops, %0d CS0 ops, %0d MCU ops", ncs1, ncs0, mcu_ops);
`ifndef NOMCU
		check(mcu_ops > 100, "MCU traffic ran", mcu_ops, 100);
`endif
		reg_read(8'h32, "counter after random phase", n_bkw[15:0]);
		reg_read(8'h30, "dirty after random phase", 16'h0001);

		//-------------------------------------------------
		// 7. whole SDRAM against the reference
		//-------------------------------------------------
		#5000;
		all_words_match;
		check(mem.errors == 0, "SDRAM model protocol errors", mem.errors, 0);
		check(wait_hazards == 0, "ST_WAIT mask off when nwait falls", wait_hazards, 0);

		//-------------------------------------------------
		// 8. disabling again: CS1 back to the old answers, card kept
		//-------------------------------------------------
		set_ctrl(16'h0300);
		sat_rd(1, 24'hfffffe, 16'hffff, "disabled again: ID word");
		sat_rd(1, 24'h000001, 16'hffff, "disabled again: window");
		set_ctrl(16'h3300);
		sat_rd(1, 24'hfffffe, 16'hff5c, "disabled again: 4M ID");
		set_ctrl(16'h4300);
		sat_rd(1, 24'hfffffe, 16'h0021, "re-enabled: ID");
		bk_read(24'h000041, "re-enabled: card kept");

		$display("tb_bk: %0d checks, %0d failed", n_chk, n_fail);
		$display("RESULT %s: %0d failures, %0d SDRAM errors",
			(n_fail==0 && mem.errors==0) ? "PASS" : "FAIL", n_fail, mem.errors);
		$finish;
	end

	// guard against a hang
	initial begin
		#400000000;
		$display("RESULT FAIL: timeout");
		$finish;
	end

endmodule
