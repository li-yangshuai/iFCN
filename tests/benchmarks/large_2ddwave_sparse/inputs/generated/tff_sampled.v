module ifcn_cut_tff_sampled(q0,i0,i1,d0);
input q0,i0,i1;
output d0;
wire d0,n0,n1,n2,n3,n4;
assign n0=~q0;
assign n1=i0&i1;
assign n2=~n1;
assign n3=q0&n2;
assign n4=n0&n1;
assign d0=n3|n4;
endmodule
