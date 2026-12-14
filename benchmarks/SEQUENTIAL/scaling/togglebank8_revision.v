// Revision scaling fixture: 8 state bits; initial state supplied externally.
module togglebank8_revision(input wire clk, output reg [7:0] q);
 always @(posedge clk) q <= ~q;
endmodule
