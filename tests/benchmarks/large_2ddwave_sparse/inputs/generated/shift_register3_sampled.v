module ifcn_cut_shift_register3_sampled(q0,q1,q2,i0,i1,d0,d1,d2);
input q0,q1,q2,i0,i1;
output d0,d1,d2;
wire d0,d1,d2,n0,n1,n2,n4,n5,n7,n8;
assign n0=q1&i0;
assign n1=~i0;
assign n2=n1&q2;
assign d2=n2|n0;
assign n4=q1&n1;
assign n5=q0&i0;
assign d1=n4|n5;
assign n7=q0&n1;
assign n8=i0&i1;
assign d0=n7|n8;
endmodule
