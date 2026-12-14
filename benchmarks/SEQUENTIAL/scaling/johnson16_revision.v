// Sixteen-bit revision scaling stress test.
module johnson16_revision(input wire clk,output reg [15:0] q);
 always @(posedge clk) q <= {q[14:0],~q[15]};
endmodule
