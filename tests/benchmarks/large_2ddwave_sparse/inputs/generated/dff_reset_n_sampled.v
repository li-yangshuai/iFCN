module ifcn_cut_dff_reset_n_sampled(q0,i0,i1,i2,d0);
input q0,i0,i1,i2;
output d0;
wire d0,n0,n1,n2,n3;
assign n0=~i1;
assign n1=q0&n0;
assign n2=i0&i1;
assign n3=n1|n2;
assign d0=i2&n3;
endmodule
