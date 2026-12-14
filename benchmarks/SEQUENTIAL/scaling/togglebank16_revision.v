// Sixteen-bit revision scaling stress test.
module togglebank16_revision(input wire clk,output reg [15:0] q);
 always @(posedge clk) q <= ~q;
endmodule
