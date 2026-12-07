// Fixture for test_79_inlay_hints.sh (plan.md §6.56).
module ihx_leaf (input logic clk, input logic rst);
endmodule
module ihx_top;
  function int ihx_f(int a, int b); return a + b; endfunction
  logic c, r;
  int v;
  ihx_leaf u0 (c, r);
  initial v = ihx_f(1, v);
  initial v = ihx_f(.a(1), .b(2));
endmodule
