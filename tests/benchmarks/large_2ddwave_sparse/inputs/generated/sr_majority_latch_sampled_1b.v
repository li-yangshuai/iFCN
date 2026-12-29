module ifcn_cut_sr_majority_latch_sampled_1b(q0,i0,i1,d0);
input q0,i0,i1;
output d0;
wire d0,n0,n1,n2,n3;
assign n0=~i0;
assign n1=i1&n0;
assign n2=i1|n0;
assign n3=q0&n2;
assign d0=n1|n3;
endmodule
