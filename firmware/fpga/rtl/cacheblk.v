///////////////////////////////////////////////////////
// Module: Cache Block manager                       //
///////////////////////////////////////////////////////

// One 8-byte line per bus.
//
// Changes from the stock block:
// - A write to the line no longer drops a fill word that arrives in the
//   same clock. (Stock gave the update priority, lost the fill word, and
//   still marked it valid, so the old line's data stayed there.)
// - Bytes written while their word is still unfilled are marked, so the
//   fill, which may carry older SDRAM data, leaves them alone.
// - The other bus's writes are applied when the SDRAM controller issues
//   them (upd_other = wr_done), not when the other bus posts them. Every
//   read issued before that write has delivered its data by then, so the
//   line can't be refilled with the old value afterwards.
// - line_ok says the line has been requested at least once (the stock
//   reset address 0x2aaaaa8 was a real address that hit garbage).
// - fill_busy tells cachebus not to start a new miss while words of the
//   last one are still arriving.
// - fill_we/fill_idx/fill_data hand cachebus the word in the clock it
//   arrives.

module cacheblk(
	reset, clk,
	cache_addr, cache_data1d, cache_valid, line_ok, fill_busy,
	data_valid, cdata, data_idx,
	upd_own, umask_o, uaddr_o, udata_o,
	upd_other, umask_x, uaddr_x, udata_x,
	cache_invalid, iaddr,
	fill_we, fill_idx, fill_data
);

///////////////////////////////////////////////////////
// Pins                                              //
///////////////////////////////////////////////////////

	// system
	input reset;
	input clk;

	// cache interface
	output[25:3] cache_addr;
	output[63:0] cache_data1d;
	output[ 3:0] cache_valid;
	output line_ok;
	output fill_busy;
	input data_valid;       // a fill word for this bus
	input[15:0] cdata;
	input[ 1:0] data_idx;

	// update from this bus (when it posts the write)
	input upd_own;
	input[ 1:0] umask_o;
	input[25:0] uaddr_o;
	input[15:0] udata_o;

	// update from the other bus (when the write reaches SDRAM)
	input upd_other;
	input[ 1:0] umask_x;
	input[25:0] uaddr_x;
	input[15:0] udata_x;

	// cache invalid
	input cache_invalid;
	input[25:0] iaddr;

	// fill word bypass
	output fill_we;
	output[ 1:0] fill_idx;
	output[15:0] fill_data;


///////////////////////////////////////////////////////
// cache block manager                               //
///////////////////////////////////////////////////////

	reg[15:0] cache_data[3:0];
	reg[25:3] cache_addr;
	reg[ 3:0] cache_valid;
	reg[ 7:0] keep;         // per byte: written during the fill
	reg line_ok;

	assign cache_data1d = {cache_data[3],cache_data[2],cache_data[1],cache_data[0]};
	assign fill_busy = line_ok && (cache_valid!=4'hf);

	wire hit_o = upd_own   && line_ok && uaddr_o[25:3]==cache_addr;
	wire hit_x = upd_other && line_ok && uaddr_x[25:3]==cache_addr;

	assign fill_we   = data_valid;
	assign fill_idx  = data_idx;
	assign fill_data = cdata;

	genvar i, j;
	generate
		for(i=0; i<4; i=i+1) begin : word
			wire fw = data_valid && data_idx==i && !cache_valid[i];
			for(j=0; j<2; j=j+1) begin : byte
				wire bo = hit_o && uaddr_o[2:1]==i && umask_o[j]==0;
				wire bx = hit_x && uaddr_x[2:1]==i && umask_x[j]==0;
				wire bf = fw && !keep[i*2+j];

				always @(posedge clk)
				begin
					if(bo)
						cache_data[i][j*8+7:j*8] <= udata_o[j*8+7:j*8];
					else if(bx)
						cache_data[i][j*8+7:j*8] <= udata_x[j*8+7:j*8];
					else if(bf)
						cache_data[i][j*8+7:j*8] <= cdata[j*8+7:j*8];
				end

				always @(negedge reset or posedge clk)
				begin
					if(reset==0)
						keep[i*2+j] <= 1'b0;
					else if(cache_invalid)
						keep[i*2+j] <= 1'b0;
					else if((bo || bx) && !cache_valid[i])
						keep[i*2+j] <= 1'b1;
				end
			end

			always @(negedge reset or posedge clk)
			begin
				if(reset==0)
					cache_valid[i] <= 1'b0;
				else if(cache_invalid)
					cache_valid[i] <= 1'b0;
				else if(data_valid && data_idx==i)
					cache_valid[i] <= 1'b1;
			end
		end
	endgenerate

	// cache_addr
	always @(negedge reset or posedge clk)
	begin
		if(reset==0) begin
			cache_addr <= 23'h555555;
			line_ok <= 1'b0;
		end else if(cache_invalid)begin
			cache_addr <= iaddr[25:3];
			line_ok <= 1'b1;
		end
	end

endmodule
