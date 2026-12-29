module ifcn_cut_d_latch_sampled_state_equation_1b(q0,i0,i1,d0);
input q0,i0,i1;
output d0;
wire d0,n0,n1,n2;
assign n0=~i0;
assign n1=q0&n0;
assign n2=i1&i0;
assign d0=n1|n2;
endmodule
