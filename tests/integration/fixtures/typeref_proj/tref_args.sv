// tref_args.sv — fixture for test_68_reference_leftovers.sh (plan.md §6.48
// S2): names in #(...) and casts may be values; tref_nope and tref_bad_w
// are declared nowhere.

module tref_args;
  import tref_pkg::*;
  tref_box #(tref_item) ok_box;
  tref_box #(tref_nope) bad_box;
  logic [7:0] x, y;
  initial begin y = tref_w'(x); y = tref_bad_w'(x); end
endmodule
