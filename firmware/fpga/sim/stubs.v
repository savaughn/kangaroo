// Lint-only stand-ins for the Quartus IP (PLL, FIFO) used by SSMaster.
module mainpll(input inclk0, output c0, output c1, output locked);
	assign c0 = inclk0; assign c1 = ~inclk0; assign locked = 1'b1;
endmodule
module cdcfifo(input sclr, input clock, input rdreq, output[15:0] q, input wrreq,
	input[15:0] data, output empty, output[10:0] usedw, output full);
	assign q = 0; assign empty = 1; assign usedw = 0; assign full = 0;
endmodule
