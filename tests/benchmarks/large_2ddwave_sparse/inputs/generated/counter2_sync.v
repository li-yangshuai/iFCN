module ifcn_cut_counter2_sync(q0,q1,i0,i1,d0,d1);
input q0,q1,i0,i1;
output d0,d1;
wire d0,d1,n0,n1,n2,n3,n4,n5,n6,n7,n9,n10,n11;
assign n0=~q1;
assign n1=~q0;
assign n2=~i0;
assign n3=~i1;
assign n4=q1&i0;
assign n5=n0|n2;
assign n6=q1|i0;
assign n7=n3&n6;
assign d1=n5&n7;
assign n9=q0&n5;
assign n10=n1&n4;
assign n11=n9|n10;
assign d0=n3&n11;
endmodule
