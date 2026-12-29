module ifcn_cut_johnson8_revision(q0,q1,q2,q3,q4,q5,q6,q7,d0,d1,d2,d3,d4,d5,d6,d7);
input q0,q1,q2,q3,q4,q5,q6,q7;
output d0,d1,d2,d3,d4,d5,d6,d7;
wire d0,d1,d2,d3,d4,d5,d6,d7;
assign d0=~q7;
assign d1=q0;
assign d2=q1;
assign d3=q2;
assign d4=q3;
assign d5=q4;
assign d6=q5;
assign d7=q6;
endmodule
