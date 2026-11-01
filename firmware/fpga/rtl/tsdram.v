///////////////////////////////////////////////////////
// Module: Tiny SDRAM Controller (A-bus first)       //
///////////////////////////////////////////////////////

// Two request ports share one SDRAM. Port A (Saturn A-bus) always wins and
// its first command goes out on the cycle the request appears. Port B
// (STM32) and refresh only start a command step when guard_ok says the
// A-bus can't present a request within the next few cycles, so whatever
// they leave behind is cleared before A needs the bank.
//
// Rows stay open after an access (explicit PRE, no auto precharge). Each
// command step is chosen from the bank state every cycle: hit -> READ or
// WRITE, other row open -> PRE, bank idle -> ACT.
//
// Reads are BL4 starting at the requested word (sequential burst wraps in
// the 8-byte line), so the word the bus is waiting for comes first.
//
// Refresh is owed every reg_sdram[9:0] cycles. Owed refreshes are run when
// the A-bus is quiet, in a batch when port B is idle too. At REF_FORCE owed
// (JEDEC allows 8 postponed) refresh runs even without the guard.
//
// cmd_req encoding of the stock controller is gone; each port has
// req/we/mask/addr/din and gets a one-cycle ack when its READ or WRITE
// command is issued.

module tsdram(
	reset,
	clk,
	reg_sdram,

	ext_refresh,
	guard_ok,

	a_req, a_we, a_mask, a_addr, a_din, a_new, a_ack,
	b_req, b_we, b_mask, b_addr, b_din, b_ack,

	cmd_dout,
	data_valid,
	data_ab,
	data_idx,

	wr_done,
	wr_ab,
	wr_addr,
	wr_mask,
	wr_data,

	ref_forced,

	sd_cke,
	sd_cs,
	sd_ras,
	sd_cas,
	sd_we,
	sd_addr,
	sd_ba,
	sd_dqm,
	sd_din,
	sd_dout,
	sd_oe
);

	input reset;
	input clk;
	input [11:0] reg_sdram;

	input ext_refresh;
	input guard_ok;

	input a_req;
	input a_we;
	input [ 1:0] a_mask;
	input [25:0] a_addr;
	input [15:0] a_din;
	input a_new;            // a_addr changed source last clock
	output a_ack;

	input b_req;
	input b_we;
	input [ 1:0] b_mask;
	input [25:0] b_addr;
	input [15:0] b_din;
	output b_ack;

	output[15:0] cmd_dout;
	output data_valid;
	output data_ab;
	output[ 1:0] data_idx;

	output wr_done;
	output wr_ab;
	output[25:0] wr_addr;
	output[ 1:0] wr_mask;
	output[15:0] wr_data;

	output ref_forced;

	output sd_cke;
	output sd_cs;
	output sd_ras;
	output sd_cas;
	output sd_we;
	output[12:0] sd_addr;
	output[ 1:0] sd_ba;
	output[ 1:0] sd_dqm;
	input [15:0] sd_din;
	output[15:0] sd_dout;
	output sd_oe;

///////////////////////////////////////////////////////
// Module Parameters                                 //
///////////////////////////////////////////////////////

	// default: MT48LC32M16A2-75 512Mb
	// bank(4) x row(8192) x col(1024)
	parameter tRC  = 7;
	parameter tRAS = 5;
	parameter tRCD = 2;
	parameter tCL  = 2;
	parameter tWR  = 2;
	parameter tRP  = 2;
	parameter tRFC = 7;
	parameter tRRD = 2;
	parameter tCK  = 10;

	parameter BL = 4;

	// owed refreshes: batch above 0 when quiet, before port B above
	// REF_HI, ignore the guard at REF_FORCE
	parameter REF_HI = 4;
	parameter REF_FORCE = 7;

	localparam tPOR_count = (200000/tCK) + 100;

	// read data is on the bus BL cycles; a WRITE must wait until the
	// SDRAM has let go of DQ (last word + tOH)
	localparam RD_TO_WR = BL + tCL + 1;


///////////////////////////////////////////////////////
// Address Map                                       //
///////////////////////////////////////////////////////

	// A31 - A26 [A25 - A13] [A12 A11] [A10 - A1] A0
	//           [R12 -  R0] [ B1  B0] [ C9 - C0]      64MB
	//
	// A31 - A25 [A24 - A12] [A11 A10] [ A9 - A1] A0
	//           [R12 -  R0] [ B1  B0] [ C8 - C0]      32MB
	//
	// A31 - A24 [A23 - A12] [A11 A10] [ A9 - A1] A0
	//           [R11 -  R0] [ B1  B0] [ C8 - C0]      16MB
	//
	// A31 - A23 [A22 - A11] [A10  A9] [ A8 - A1] A0
	//           [R11 -  R0] [ B1  B0] [ C7 - C0]       8MB

	wire[1:0] sdtype = reg_sdram[11:10];

	// column without A10 (no auto precharge here)
	function[12:0] col_of;
		input[1:0] t;
		input[25:0] a;
		begin
			col_of =
				(t==2'b11)? {3'b000,  a[10:1]} :
				(t==2'b10)? {4'b0000, a[ 9:1]} :
				(t==2'b01)? {4'b0000, a[ 9:1]} :
				            {5'b00000,a[ 8:1]} ;
		end
	endfunction

	function[1:0] bank_of;
		input[1:0] t;
		input[25:0] a;
		begin
			bank_of =
				(t==2'b11)? a[12:11] :
				(t==2'b10)? a[11:10] :
				(t==2'b01)? a[11:10] :
				            a[10: 9] ;
		end
	endfunction

	function[12:0] row_of;
		input[1:0] t;
		input[25:0] a;
		begin
			row_of =
				(t==2'b11)? a[25:13] :
				(t==2'b10)? a[24:12] :
				(t==2'b01)? {1'b0, a[23:12]} :
				            {1'b0, a[22:11]} ;
		end
	endfunction


///////////////////////////////////////////////////////
// Bank state                                        //
///////////////////////////////////////////////////////

	reg[ 3:0] bopen;
	reg[12:0] brow0, brow1, brow2, brow3;
	// cycles since the command: set to 1 on the clock that registers it,
	// so a command k clocks later sees k
	reg[ 3:0] s_act0, s_act1, s_act2, s_act3;   // cycles since ACT
	reg[ 2:0] s_pre0, s_pre1, s_pre2, s_pre3;   // cycles since PRE
	reg[ 2:0] s_wr0, s_wr1, s_wr2, s_wr3;       // cycles since WRITE
	reg[ 3:0] s_rd;                             // cycles since READ
	reg[ 1:0] rd_bank;
	reg[ 1:0] s_act_any;
	reg[ 3:0] s_ref;

	// Bank timing checks. These are plain wires, not functions that read
	// the state registers: a continuous assign of such a function only
	// re-evaluates when its arguments change (simulation would then
	// disagree with synthesis).
	function f_can_pre;
		input[3:0] sa;
		input[2:0] sw;
		input reading;      // a burst from this bank is still coming out
		begin
			f_can_pre = (sa >= tRAS) && (sw >= tWR) && !reading;
		end
	endfunction

	function f_can_act;
		input[3:0] sa;
		input[2:0] sp;
		input[1:0] saa;
		input[3:0] sr;
		begin
			f_can_act = (sp >= tRP) && (sa >= tRC) && (saa >= tRRD) && (sr >= tRFC);
		end
	endfunction

	wire rd_busy = (s_rd < BL);
	wire[3:0] pre_ok = {
		f_can_pre(s_act3, s_wr3, rd_busy && rd_bank==3),
		f_can_pre(s_act2, s_wr2, rd_busy && rd_bank==2),
		f_can_pre(s_act1, s_wr1, rd_busy && rd_bank==1),
		f_can_pre(s_act0, s_wr0, rd_busy && rd_bank==0)};
	wire[3:0] act_ok = {
		f_can_act(s_act3, s_pre3, s_act_any, s_ref),
		f_can_act(s_act2, s_pre2, s_act_any, s_ref),
		f_can_act(s_act1, s_pre1, s_act_any, s_ref),
		f_can_act(s_act0, s_pre0, s_act_any, s_ref)};
	wire[3:0] rcd_ok = {s_act3>=tRCD, s_act2>=tRCD, s_act1>=tRCD, s_act0>=tRCD};
	wire rd_ok = (s_rd >= BL);
	wire wr_ok = (s_rd >= RD_TO_WR);

	wire all_closed = (bopen==0);
	wire can_preall = ((~bopen | pre_ok) == 4'hf);
	wire can_ref = all_closed && (s_pre0>=tRP) && (s_pre1>=tRP) &&
		(s_pre2>=tRP) && (s_pre3>=tRP) && (s_ref>=tRFC);

	wire[12:0] brow_sel_a, brow_sel_b;


///////////////////////////////////////////////////////
// Per-port next command                             //
///////////////////////////////////////////////////////

	localparam K_NONE=3'd0, K_ACT=3'd1, K_PRE=3'd2, K_RD=3'd3, K_WR=3'd4,
	           K_REF=3'd5, K_PREALL=3'd6;

	// Port A's address decode is registered one clock ahead. The Saturn
	// address is stable for several clocks before ss_rd_start, so the
	// registered decode is ready in the clock the request appears and A
	// still issues in that clock. When a_addr changes source (the write
	// buffer's head changed, a_new), A waits one clock for the decode.
	reg[1:0]  a_bank;
	reg[12:0] a_row;
	reg[12:0] a_col;

	always @(posedge clk)
	begin
		a_bank <= bank_of(sdtype, a_addr);
		a_row  <= row_of(sdtype, a_addr);
		a_col  <= col_of(sdtype, a_addr);
	end

	wire a_dec_ok = !a_new;
	// bus B's address, mask and data are registered once more before the
	// decode (they come from the ST_ALE address latch; the STM32 holds them
	// for the whole access)
	reg[25:0] b_addr_r;
	reg[ 1:0] b_mask_r;
	reg[15:0] b_din_r;
	reg b_we_r, b_req_r;
	always @(posedge clk)
	begin
		b_addr_r <= b_addr;
		b_mask_r <= b_mask;
		b_din_r <= b_din;
		b_we_r <= b_we;
		b_req_r <= b_req && !b_ack;
	end

	wire[1:0]  b_bank = bank_of(sdtype, b_addr_r);
	wire[12:0] b_col  = col_of(sdtype, b_addr_r);
	wire[12:0] b_row  = row_of(sdtype, b_addr_r);

	assign brow_sel_a = (a_bank==0)? brow0 : (a_bank==1)? brow1 : (a_bank==2)? brow2 : brow3;
	assign brow_sel_b = (b_bank==0)? brow0 : (b_bank==1)? brow1 : (b_bank==2)? brow2 : brow3;

	wire a_open = bopen[a_bank];
	wire a_hit  = a_open && brow_sel_a==a_row;
	wire[2:0] a_kind =
		!a_dec_ok ? K_NONE :
		a_hit  ? ((rcd_ok[a_bank] && (a_we ? wr_ok : rd_ok)) ? (a_we ? K_WR : K_RD) : K_NONE) :
		a_open ? (pre_ok[a_bank] ? K_PRE : K_NONE) :
		         (act_ok[a_bank] ? K_ACT : K_NONE);

	wire b_open = bopen[b_bank];
	wire b_hit  = b_open && brow_sel_b==b_row;
	wire[2:0] b_kind =
		b_hit  ? ((rcd_ok[b_bank] && (b_we_r ? wr_ok : rd_ok)) ? (b_we_r ? K_WR : K_RD) : K_NONE) :
		b_open ? (pre_ok[b_bank] ? K_PRE : K_NONE) :
		         (act_ok[b_bank] ? K_ACT : K_NONE);

	wire[2:0] r_kind =
		!all_closed ? (can_preall ? K_PREALL : K_NONE) :
		              (can_ref ? K_REF : K_NONE);


///////////////////////////////////////////////////////
// Port B, one clock behind                          //
///////////////////////////////////////////////////////

	// Bus B has no deadline, so its step is worked out from this clock's
	// bank state and issued in the next clock (the long path from the STM32
	// address through the row compare no longer reaches the command
	// registers). It is issued only if nothing was issued in between:
	// then the bank state is unchanged and the timing counters have only
	// moved on, so the step is still legal.
	reg bq_v;
	reg[2:0] bq_kind;
	reg[1:0] bq_bank;
	reg[12:0] bq_row;
	reg[12:0] bq_col;
	reg[25:0] bq_addr;
	reg[1:0] bq_mask;
	reg[15:0] bq_din;
	reg issued_q;
	wire go;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			bq_v <= 0;
			issued_q <= 0;
		end else begin
			bq_v <= b_req_r && b_req && !b_ack;
			bq_kind <= b_kind;
			bq_bank <= b_bank;
			bq_row <= b_row;
			bq_col <= b_col;
			bq_addr <= b_addr_r;
			bq_mask <= b_mask_r;
			bq_din <= b_din_r;
			issued_q <= go;
		end
	end

	// bus B holds its request until the ack, so bq_v (from last clock's
	// b_req) is enough; the raw b_req is a long path from the STM32 address
	wire bq_go = bq_v && !issued_q && (bq_kind!=K_NONE);


///////////////////////////////////////////////////////
// Refresh debt                                      //
///////////////////////////////////////////////////////

	reg[15:0] ref_count;
	reg[ 3:0] ref_debt;
	reg por_done;
	wire ref_issue;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			ref_count <= tPOR_count[15:0];
		end else if(ref_count==0 && por_done) begin
			ref_count <= {6'b0, reg_sdram[9:0]};
		end else if(ref_count) begin
			ref_count <= ref_count-1'b1;
		end
	end

	wire ref_tick = (ref_count==0 && por_done);

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			ref_debt <= 0;
		end else begin
			case({ref_tick, ref_issue})
			2'b10: if(ref_debt!=4'hf) ref_debt <= ref_debt+1'b1;
			2'b01: ref_debt <= ref_debt-1'b1;
			default: ;
			endcase
		end
	end


///////////////////////////////////////////////////////
// Arbiter                                           //
///////////////////////////////////////////////////////

	// 0: none, 1: A, 2: B, 3: refresh
	wire ref_want   = (ref_debt!=0);
	wire ref_must   = (ref_debt>=REF_FORCE);
	wire[1:0] who =
		a_req                                       ? 2'd1 :
		ref_must                                    ? 2'd3 :
		(guard_ok && ref_want && (!bq_v || ref_debt>=REF_HI)) ? 2'd3 :
		(guard_ok && bq_go)                         ? 2'd2 :
		                                              2'd0 ;

	wire[2:0] kind =
		(who==2'd1)? a_kind :
		(who==2'd2)? bq_kind :
		(who==2'd3)? r_kind : K_NONE;

	wire[1:0]  sel_bank = (who==2'd1)? a_bank : bq_bank;
	wire[12:0] sel_row  = (who==2'd1)? a_row  : bq_row;
	wire[12:0] sel_col  = (who==2'd1)? a_col  : bq_col;
	wire[25:0] sel_addr = (who==2'd1)? a_addr : bq_addr;
	wire[ 1:0] sel_mask = (who==2'd1)? a_mask : bq_mask;
	wire[15:0] sel_din  = (who==2'd1)? a_din  : bq_din;

	assign go = por_done && (kind!=K_NONE);
	assign ref_issue = go && (kind==K_REF);
	assign ref_forced = ref_issue && ref_must && !guard_ok;

	assign a_ack = go && (who==2'd1) && (kind==K_RD || kind==K_WR);
	assign b_ack = go && (who==2'd2) && (kind==K_RD || kind==K_WR);


///////////////////////////////////////////////////////
// Command register and bank bookkeeping             //
///////////////////////////////////////////////////////

	reg[ 3:0] m_cmd;
	reg[ 1:0] m_dqm;
	reg[ 1:0] m_ba;
	reg[12:0] m_addr;
	reg[15:0] m_dout;
	reg m_cke;
	reg m_oe;

	localparam CMD_NOP=4'b0111, CMD_ACT=4'b0011, CMD_RD=4'b0101,
	           CMD_WR=4'b0100, CMD_PRE=4'b0010, CMD_REF=4'b0001,
	           CMD_MRS=4'b0000, CMD_INH=4'b1111;

	function[3:0] sat4;
		input[3:0] v;
		begin
			sat4 = (v==4'hf)? v : v+1'b1;
		end
	endfunction

	function[2:0] sat3;
		input[2:0] v;
		begin
			sat3 = (v==3'h7)? v : v+1'b1;
		end
	endfunction

	function[1:0] sat2;
		input[1:0] v;
		begin
			sat2 = (v==2'h3)? v : v+1'b1;
		end
	endfunction

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			m_cmd <= CMD_INH;
			m_dqm <= 2'b11;
			m_ba <= 0;
			m_addr <= 13'h1fff;
			m_dout <= 0;
			m_oe <= 0;
			m_cke <= 0;
			por_done <= 0;
			bopen <= 0;
			brow0 <= 0; brow1 <= 0; brow2 <= 0; brow3 <= 0;
			s_act0 <= 4'hf; s_act1 <= 4'hf; s_act2 <= 4'hf; s_act3 <= 4'hf;
			s_pre0 <= 3'h7; s_pre1 <= 3'h7; s_pre2 <= 3'h7; s_pre3 <= 3'h7;
			s_wr0 <= 3'h7; s_wr1 <= 3'h7; s_wr2 <= 3'h7; s_wr3 <= 3'h7;
			s_rd <= 4'hf;
			rd_bank <= 0;
			s_act_any <= 2'h3;
			s_ref <= 4'hf;
		end else if(!por_done) begin
			// power-up sequence of the stock controller
			if(ref_count==500) begin
				m_cke <= 1;
			end else if(ref_count==40) begin
				m_cmd <= CMD_PRE;
				m_addr <= 13'h1fff;
			end else if(ref_count==30) begin
				m_cmd <= CMD_REF;
			end else if(ref_count==20) begin
				m_cmd <= CMD_REF;
			end else if(ref_count==10) begin
				m_cmd <= CMD_MRS;
				// CL=2 RBL=4 WBL=1, sequential
				m_addr <= {3'b000,1'b1,2'b00,3'b010,4'b0010};
			end else if(ref_count==0) begin
				m_cmd <= CMD_NOP;
				m_dqm <= 2'b00;
				por_done <= 1;
			end else begin
				m_cmd <= CMD_NOP;
			end
		end else begin
			s_act0 <= sat4(s_act0); s_act1 <= sat4(s_act1);
			s_act2 <= sat4(s_act2); s_act3 <= sat4(s_act3);
			s_pre0 <= sat3(s_pre0); s_pre1 <= sat3(s_pre1);
			s_pre2 <= sat3(s_pre2); s_pre3 <= sat3(s_pre3);
			s_wr0 <= sat3(s_wr0); s_wr1 <= sat3(s_wr1);
			s_wr2 <= sat3(s_wr2); s_wr3 <= sat3(s_wr3);
			s_rd <= sat4(s_rd);
			s_act_any <= sat2(s_act_any);
			s_ref <= sat4(s_ref);

			m_cmd <= CMD_NOP;
			m_dqm <= 2'b00;
			m_oe <= 0;

			if(go) begin
				case(kind)
				K_ACT: begin
					m_cmd <= CMD_ACT;
					m_ba <= sel_bank;
					m_addr <= sel_row;
					bopen[sel_bank] <= 1'b1;
					case(sel_bank)
					2'd0: begin brow0 <= sel_row; s_act0 <= 1; end
					2'd1: begin brow1 <= sel_row; s_act1 <= 1; end
					2'd2: begin brow2 <= sel_row; s_act2 <= 1; end
					2'd3: begin brow3 <= sel_row; s_act3 <= 1; end
					endcase
					s_act_any <= 1;
				end
				K_PRE: begin
					m_cmd <= CMD_PRE;
					m_ba <= sel_bank;
					m_addr <= 13'h0000;
					bopen[sel_bank] <= 1'b0;
					case(sel_bank)
					2'd0: s_pre0 <= 1;
					2'd1: s_pre1 <= 1;
					2'd2: s_pre2 <= 1;
					2'd3: s_pre3 <= 1;
					endcase
				end
				K_PREALL: begin
					m_cmd <= CMD_PRE;
					m_addr <= 13'h0400;
					if(bopen[0]) s_pre0 <= 1;
					if(bopen[1]) s_pre1 <= 1;
					if(bopen[2]) s_pre2 <= 1;
					if(bopen[3]) s_pre3 <= 1;
					bopen <= 0;
				end
				K_REF: begin
					m_cmd <= CMD_REF;
					s_ref <= 1;
				end
				K_RD: begin
					m_cmd <= CMD_RD;
					m_ba <= sel_bank;
					m_addr <= sel_col;
					s_rd <= 1;
					rd_bank <= sel_bank;
				end
				K_WR: begin
					m_cmd <= CMD_WR;
					m_ba <= sel_bank;
					m_addr <= sel_col;
					m_dqm <= sel_mask;
					m_dout <= sel_din;
					m_oe <= 1;
					case(sel_bank)
					2'd0: s_wr0 <= 1;
					2'd1: s_wr1 <= 1;
					2'd2: s_wr2 <= 1;
					2'd3: s_wr3 <= 1;
					endcase
				end
				default: ;
				endcase
			end
		end
	end


///////////////////////////////////////////////////////
// Read data return                                  //
///////////////////////////////////////////////////////

	// The stock controller samples the first word three clocks after the
	// clock that registers READ (cl_count/data_valid). Keep that exactly:
	// it is what the board's SDRAM timing was tuned to.
	reg dl0, dl1, dl2;
	reg t0_ab, t1_ab, t2_ab;
	reg[1:0] t0_idx, t1_idx, t2_idx;
	reg[1:0] cap_left;
	reg cap_ab;
	reg[1:0] cap_idx;

	wire rd_issue = go && (kind==K_RD);

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			dl0 <= 0; dl1 <= 0; dl2 <= 0;
			cap_left <= 0;
		end else begin
			dl0 <= rd_issue;
			t0_ab <= (who==2'd2);
			t0_idx <= sel_addr[2:1];
			dl1 <= dl0; t1_ab <= t0_ab; t1_idx <= t0_idx;
			dl2 <= dl1; t2_ab <= t1_ab; t2_idx <= t1_idx;

			if(dl2) begin
				cap_left <= BL-1;
				cap_ab <= t2_ab;
				cap_idx <= t2_idx+1'b1;
			end else if(cap_left) begin
				cap_left <= cap_left-1'b1;
				cap_idx <= cap_idx+1'b1;
			end
		end
	end

	assign data_valid = dl2 || (cap_left!=0);
	assign data_ab  = dl2 ? t2_ab  : cap_ab;
	assign data_idx = dl2 ? t2_idx : cap_idx;

	wire[15:0] cmd_dout = sd_din;


///////////////////////////////////////////////////////
// Write commit report (for the other cache)         //
///////////////////////////////////////////////////////

	reg wr_done;
	reg wr_ab;
	reg[25:0] wr_addr;
	reg[ 1:0] wr_mask;
	reg[15:0] wr_data;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			wr_done <= 0;
		end else begin
			wr_done <= go && (kind==K_WR);
			wr_ab <= (who==2'd2);
			wr_addr <= sel_addr;
			wr_mask <= sel_mask;
			wr_data <= sel_din;
		end
	end


///////////////////////////////////////////////////////
// SDRAM signals                                     //
///////////////////////////////////////////////////////

	assign sd_cke = m_cke;
	assign {sd_cs, sd_ras, sd_cas, sd_we} = m_cmd;
	assign sd_addr = m_addr;
	assign sd_ba = m_ba;
	assign sd_dqm = m_dqm;
	assign sd_dout = m_dout;
	assign sd_oe = m_oe;

endmodule
