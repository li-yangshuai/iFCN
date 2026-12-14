// Revision scaling fixture: 8 state bits; initial state supplied externally.
module johnson8_revision(input wire clk, output reg [7:0] q);
 always @(posedge clk) q <= {q[6:0], ~q[7]};
endmodule
