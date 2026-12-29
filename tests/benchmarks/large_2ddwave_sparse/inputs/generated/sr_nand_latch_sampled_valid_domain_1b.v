module ifcn_cut_sr_nand_latch_sampled_valid_domain_1b(q0,i0,i1,d0);
input q0,i0,i1;
output d0;
wire d0,n0,n1;
assign n0=~i1;
assign n1=i0&q0;
assign d0=n0|n1;
endmodule
