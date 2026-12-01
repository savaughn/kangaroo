///////////////////////////////////////////////////////
// Module: Cached Bus Controller                     //
///////////////////////////////////////////////////////

// POSTED=0 (STM32 bus): as stock. Writes hold nwait low until the SDRAM
// write is issued; the bus keeps addr/wdata stable meanwhile.
//
// POSTED=1 (Saturn A-bus): writes go into a 2-entry buffer and nwait stays
// high. Games that turn external wait off end the write cycle on their own
// schedule, so the write can't wait for the SDRAM (stock latched it whenever
// memhub got round to it). The address and byte strobes are taken in the
// clock the write is seen. The data is sampled for WTRACK more clocks while
// CS is low, and the last sample is the one written: a data line can still
// be moving in the first clock (see the write tracking section).
// Reads wait for the buffer to drain, so they see their own writes.
//
// Both:
// - A read hit needs the word to be valid, not just the line address.
// - The missed word is returned in the clock it arrives from the SDRAM
//   (fill bypass); the controller sends it first.
// - req_now is the read request in the clock rd is seen, so the controller
//   can issue the first SDRAM command without waiting for cmd_req.
// - late counts reads still waiting when rd comes again (the bus moved on
//   without us: only possible when external wait is off).

module cachebus(
	reset, clk,
	cs, rd, wr, mask, nwait, addr, wdata, rdata,
	req, req_we, req_mask, req_addr, req_din, req_new, ack,
	cache_invalid, inv_addr, cache_update, upd_mask, upd_addr, upd_data,
	cache_addr, cache_data_1d, cache_valid, line_ok, fill_busy,
	fill_we, fill_idx, fill_data,
	late
);

	parameter POSTED = 0;
	parameter WTRACK = 4;   // POSTED: clocks of write data sampling after wr

///////////////////////////////////////////////////////
// Pins                                              //
///////////////////////////////////////////////////////

	// system
	input reset;
	input clk;

	// bus input
	input cs;
	input rd;
	input wr;
	input[1:0] mask;
	output nwait;
	input[25:0] addr;
	input[15:0] wdata;
	output[15:0] rdata;

	// request output
	output req;
	output req_we;
	output[ 1:0] req_mask;
	output[25:0] req_addr;
	output[15:0] req_din;
	output req_new;         // req_addr changed source in the last clock
	input ack;

	// own cache line
	output cache_invalid;
	output[25:0] inv_addr;
	output cache_update;
	output[ 1:0] upd_mask;
	output[25:0] upd_addr;
	output[15:0] upd_data;

	input[25:3] cache_addr;
	input[63:0] cache_data_1d;
	input[ 3:0] cache_valid;
	input line_ok;
	input fill_busy;
	input fill_we;
	input[ 1:0] fill_idx;
	input[15:0] fill_data;

	output late;


///////////////////////////////////////////////////////
// bus controller                                    //
///////////////////////////////////////////////////////

	wire[15:0] cache_data[3:0];
	assign cache_data[0] = cache_data_1d[15: 0];
	assign cache_data[1] = cache_data_1d[31:16];
	assign cache_data[2] = cache_data_1d[47:32];
	assign cache_data[3] = cache_data_1d[63:48];

	reg[15:0] rdata;
	reg[ 1:0] state;
	reg nwait;
	reg late;

	reg[25:0] r_addr;       // address of the outstanding read
	assign inv_addr = r_addr;

	localparam B_IDLE=0, B_READ=1, B_WAITDATA=2, B_WRITE=3;

	wire line_hit = line_ok && addr[25:3]==cache_addr;
	wire word_ok  = cache_valid[addr[2:1]];

	// read miss seen this clock
	wire rd_ev = (state==B_IDLE) && rd && cs;
	wire wr_ev = wr && cs;


///////////////////////////////////////////////////////
// write tracking (POSTED=1)                         //
///////////////////////////////////////////////////////

	// wr comes 30-40 ns after CS falls. On a console, a data line was seen
	// to settle later than that (tpunix/SAROO PR 387: bit 13 stored wrong
	// with the data taken in the wr clock, right with it taken 40 ns later).
	// So the write is held here first: h_addr and h_mask from the wr clock,
	// h_data sampled again every clock for WTRACK clocks, or until CS rises
	// if the cycle is shorter. The clock after the last sample (trk_done)
	// it goes into the write buffer and into bus A's own cache line.
	//
	// Nothing can overtake it: the next access is at least one A-bus clock
	// after CS rises, and by then the write is in the buffer.

	reg[2:0] trk;
	reg trk_done;
	reg[25:0] h_addr;
	reg[ 1:0] h_mask;
	reg[15:0] h_data;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			trk <= 0;
			trk_done <= 0;
		end else if(POSTED!=0) begin
			trk_done <= 0;
			if(wr_ev) begin
				h_addr <= addr;
				h_mask <= mask;
				h_data <= wdata;
				trk <= WTRACK;
				if(WTRACK==0) trk_done <= 1;
			end else if(trk!=0) begin
				if(cs) h_data <= wdata;
				if(trk==1 || !cs) begin
					trk <= 0;
					trk_done <= 1;
				end else begin
					trk <= trk-1'b1;
				end
			end
		end
	end


///////////////////////////////////////////////////////
// posted write buffer (POSTED=1)                    //
///////////////////////////////////////////////////////

	reg[1:0] wb_n;
	reg[25:0] wb_addr0, wb_addr1;
	reg[ 1:0] wb_mask0, wb_mask1;
	reg[15:0] wb_data0, wb_data1;
	wire wb_pop = (POSTED!=0) && ack && wb_n!=0;
	wire wb_push = (POSTED!=0) && trk_done;

	// The request address only changes source when the write buffer's
	// head changes (push into an empty buffer, or a pop). A read address
	// is the Saturn address, stable for clocks before rd, then latched.
	reg req_new;
	always @(negedge reset or posedge clk)
	begin
		if(reset==0)
			req_new <= 0;
		else
			req_new <= (POSTED!=0) && ((wb_push && wb_n==0) || wb_pop);
	end

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			wb_n <= 0;
		end else if(POSTED!=0) begin
			case({wb_push, wb_pop})
			2'b10: begin
				if(wb_n==0) begin
					wb_addr0 <= h_addr; wb_mask0 <= h_mask; wb_data0 <= h_data;
				end else begin
					wb_addr1 <= h_addr; wb_mask1 <= h_mask; wb_data1 <= h_data;
				end
				if(wb_n!=2) wb_n <= wb_n+1'b1;
			end
			2'b01: begin
				wb_addr0 <= wb_addr1; wb_mask0 <= wb_mask1; wb_data0 <= wb_data1;
				wb_n <= wb_n-1'b1;
			end
			2'b11: begin
				if(wb_n==1) begin
					wb_addr0 <= h_addr; wb_mask0 <= h_mask; wb_data0 <= h_data;
				end else begin
					wb_addr0 <= wb_addr1; wb_mask0 <= wb_mask1; wb_data0 <= wb_data1;
					wb_addr1 <= h_addr; wb_mask1 <= h_mask; wb_data1 <= h_data;
				end
			end
			default: ;
			endcase
		end
	end


///////////////////////////////////////////////////////
// request to the SDRAM controller                   //
///////////////////////////////////////////////////////

	// a miss in the clock rd is seen (no line fill in progress)
	wire miss_now = rd_ev && !(line_hit && word_ok) && !fill_busy;

	// read request: issue only once the previous fill is complete
	wire rd_pend = (state==B_READ) && !fill_busy;
	wire rd_req  = rd_pend || miss_now;
	wire[25:0] rd_addr = (state==B_READ)? r_addr : addr;

	// the ack that ends the read is the one for the READ command
	wire rd_go = ack && !(POSTED!=0 && wb_n!=0) && rd_req;

	generate
		if(POSTED!=0) begin : posted
			assign req      = (wb_n!=0) || rd_req;
			assign req_we   = (wb_n!=0);
			assign req_mask = (wb_n!=0)? wb_mask0 : 2'b00;
			assign req_addr = (wb_n!=0)? wb_addr0 : rd_addr;
			assign req_din  = wb_data0;
		end else begin : direct
			assign req      = rd_req || (state==B_WRITE);
			assign req_we   = (state==B_WRITE);
			assign req_mask = mask;
			assign req_addr = (state==B_WRITE)? addr : rd_addr;
			assign req_din  = wdata;
		end
	endgenerate

///////////////////////////////////////////////////////
// state machine                                     //
///////////////////////////////////////////////////////

	reg cache_invalid;
	reg cache_update;
	reg[ 1:0] upd_mask;
	reg[25:0] upd_addr;
	reg[15:0] upd_data;

	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			state <= B_IDLE;
			nwait <= 1;
			cache_invalid <= 0;
			cache_update <= 0;
			late <= 0;
		end else begin
			cache_invalid <= 0;
			cache_update <= 0;
			late <= 0;

			// own-line update when the write is accepted (POSTED: when its
			// data is final)
			if(POSTED!=0) begin
				if(trk_done) begin
					cache_update <= 1;
					upd_mask <= h_mask;
					upd_addr <= h_addr;
					upd_data <= h_data;
				end
			end else if(wr_ev && state==B_IDLE) begin
				cache_update <= 1;
				upd_mask <= mask;
				upd_addr <= addr;
				upd_data <= wdata;
			end

			if(rd && cs && state!=B_IDLE)
				late <= 1;

			case(state)
			B_IDLE: begin
				if(rd && cs) begin
					r_addr <= addr;
					if(line_hit && word_ok) begin
						// Cache命中.
						rdata <= cache_data[addr[2:1]];
					end else if(line_hit && fill_busy) begin
						// line being filled: wait for the word
						nwait <= 0;
						state <= B_WAITDATA;
					end else begin
						// Cache未命中, 发出读请求.
						nwait <= 0;
						state <= rd_go ? B_WAITDATA : B_READ;
					end
				end else if(wr && cs && POSTED==0) begin
					nwait <= 0;
					state <= B_WRITE;
				end else begin
					nwait <= 1;
				end
			end

			B_READ: begin
				if(rd_go)
					state <= B_WAITDATA;
			end

			B_WAITDATA: begin
				if(fill_we && fill_idx==r_addr[2:1]) begin
					nwait <= 1;
					rdata <= fill_data;
					state <= B_IDLE;
				end else if(cache_valid[r_addr[2:1]] && !cache_invalid) begin
					nwait <= 1;
					rdata <= cache_data[r_addr[2:1]];
					state <= B_IDLE;
				end
			end

			B_WRITE: begin
				if(ack) begin
					nwait <= 1;
					state <= B_IDLE;
				end
			end
			endcase

			// invalidate the line when the READ is actually sent; the
			// first word comes three clocks later
			cache_invalid <= rd_go;

			// write buffer full: this write is lost
			if(POSTED!=0 && trk_done && wb_n==2 && !wb_pop)
				late <= 1;
			// the bus came back while a write was still being tracked
			if(POSTED!=0 && (wr_ev || (rd && cs)) && (trk!=0 || trk_done))
				late <= 1;
		end
	end


endmodule
