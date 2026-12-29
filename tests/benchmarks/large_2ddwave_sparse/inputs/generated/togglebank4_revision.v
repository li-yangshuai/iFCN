module ifcn_cut_togglebank4_revision(q0,q1,q2,q3,d0,d1,d2,d3);
input q0,q1,q2,q3;
output d0,d1,d2,d3;
wire d0,d1,d2,d3;
assign d2=~q2;
assign d1=~q1;
assign d0=~q0;
assign d3=~q3;
endmodule
