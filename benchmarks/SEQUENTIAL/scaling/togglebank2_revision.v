// Revision scaling fixture: 2 state bits; initial state supplied externally.
module togglebank2_revision(input wire clk, output reg [1:0] q);
 always @(posedge clk) q <= ~q;
endmodule
