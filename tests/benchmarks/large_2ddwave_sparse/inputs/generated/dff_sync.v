module ifcn_cut_dff_sync(q0,i0,i1,d0);
input q0,i0,i1;
output d0;
wire d0,n0;
assign n0=~i1;
assign d0=i0&n0;
endmodule
