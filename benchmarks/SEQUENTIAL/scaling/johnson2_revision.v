// Revision scaling fixture: 2 state bits; initial state supplied externally.
module johnson2_revision(input wire clk, output reg [1:0] q);
 always @(posedge clk) q <= {q[0:0], ~q[1]};
endmodule
