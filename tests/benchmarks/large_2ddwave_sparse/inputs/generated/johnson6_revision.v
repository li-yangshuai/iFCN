module ifcn_cut_johnson6_revision(q0,q1,q2,q3,q4,q5,d0,d1,d2,d3,d4,d5);
input q0,q1,q2,q3,q4,q5;
output d0,d1,d2,d3,d4,d5;
wire d0,d1,d2,d3,d4,d5;
assign d0=~q5;
assign d1=q0;
assign d2=q1;
assign d3=q2;
assign d4=q3;
assign d5=q4;
endmodule
