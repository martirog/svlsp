// Fixture for test_89_bind.sh (plan.md §6.74).
module bindt_tgt(input logic clk);
  logic bindt_sig;
endmodule
module bindt_chk(input logic a);
endmodule
module bindt_top;
  logic bindt_sig;
  bind bindt_tgt bindt_chk u_chk(.a(bindt_sig));
  bind bindt_nowhere bindt_chk u_chk2(.a(1'b0));
endmodule
