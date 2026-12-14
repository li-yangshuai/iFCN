// Revision scaling fixture: 6 state bits; initial state supplied externally.
module johnson6_revision(input wire clk, output reg [5:0] q);
 always @(posedge clk) q <= {q[4:0], ~q[5]};
endmodule
