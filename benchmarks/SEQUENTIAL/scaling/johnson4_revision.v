// Revision scaling fixture: 4 state bits; initial state supplied externally.
module johnson4_revision(input wire clk, output reg [3:0] q);
 always @(posedge clk) q <= {q[2:0], ~q[3]};
endmodule
