// Fixture for test_81_selection_range.sh (plan.md §6.58).
class sel_c;
  function void f();
    if (ok) begin
      x = cfg.get(sel_arg, b);
    end
  endfunction
endclass
