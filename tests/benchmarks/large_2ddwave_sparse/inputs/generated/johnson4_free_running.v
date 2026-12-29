module ifcn_cut_johnson4_free_running(q0,q1,q2,q3,d0,d1,d2,d3);
input q0,q1,q2,q3;
output d0,d1,d2,d3;
wire d0,d1,d2,d3;
assign d0=~q3;
assign d1=q0;
assign d2=q1;
assign d3=q2;
endmodule
