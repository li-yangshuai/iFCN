module ifcn_cut_reconvergent_feedback_ff(q0,i0,i1,i2,d0);
input q0,i0,i1,i2;
output d0;
wire d0,n0,n1,n2,n3,n4,n5,n6,n7,n8;
assign n0=~q0;
assign n1=n0|i1;
assign n2=~i1;
assign n3=~i2;
assign n4=~i0;
assign n5=n4|n1;
assign n6=q0&n2;
assign n7=i0|n6;
assign n8=n3&n7;
assign d0=n5&n8;
endmodule
