// Fixture for test_88_implicit_return_type.sh (plan.md §6.73).
module rettype_m;
  function [7:0] rettype_f(int x);
    rettype_f = x;
  endfunction
  function int rettype_g();
    return;
  endfunction
endmodule
