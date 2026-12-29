module ifcn_cut_sr_nand_latch_sampled_topology_2b(q0,q1,i0,i1,d0,d1);
input q0,q1,i0,i1;
output d0,d1;
wire d0,d1,n0,n2;
assign n0=i1&q1;
assign d0=~n0;
assign n2=i0&q0;
assign d1=~n2;
endmodule
