// Fixture for test_72_implementation.sh (plan.md §6.52).
class gimp_base;
  virtual function void gimp_run(); endfunction
endclass
class gimp_mid extends gimp_base;
  function void gimp_run(); endfunction
endclass
class gimp_leaf extends gimp_mid;
  function void gimp_run(); endfunction
endclass
module gimp_top;
  gimp_base b;
  initial b.gimp_run();
endmodule
