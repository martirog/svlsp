// Fixture for test_74_call_hierarchy.sh (plan.md §6.54).
class chy_base;
  virtual function void chy_step(); endfunction
  task chy_tick; endtask
endclass
module chy_top;
  chy_base b;
  function int chy_helper(int x); return x; endfunction
  function void chy_all();
    b.chy_step();
    b.chy_tick;
    void'(chy_helper(1));
  endfunction
  initial b.chy_step();
endmodule
