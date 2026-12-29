module ifcn_cut_johnson2_revision(q0,q1,d0,d1);
input q0,q1;
output d0,d1;
wire d0,d1;
assign d0=~q1;
assign d1=q0;
endmodule
