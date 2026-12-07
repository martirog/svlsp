// Fixture for test_80_folding.sh (plan.md §6.57).
// Two comment lines fold.
module fld_m;
  import fld_a::*;
  import fld_b::*;
  initial begin
    if (1) begin
      $display("x");
    end
  end
`ifdef FLD_X
  int a;
`endif
endmodule
