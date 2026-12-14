// Revision scaling fixture: 4 state bits; initial state supplied externally.
module togglebank4_revision(input wire clk, output reg [3:0] q);
 always @(posedge clk) q <= ~q;
endmodule
