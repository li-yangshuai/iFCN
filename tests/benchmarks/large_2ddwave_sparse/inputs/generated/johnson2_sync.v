module ifcn_cut_johnson2_sync(q0,q1,i0,d0,d1);
input q0,q1,i0;
output d0,d1;
wire d0,d1,n0,n1;
assign n0=~i0;
assign n1=i0|q1;
assign d0=~n1;
assign d1=n0&q0;
endmodule
