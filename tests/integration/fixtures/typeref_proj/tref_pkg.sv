// tref_pkg.sv — fixture for test_52_type_references.sh (plan.md §6.21
// step 3) and test_68_reference_leftovers.sh (plan.md §6.48): the package
// tref_use.sv and tref_args.sv import.

package tref_pkg;
  class tref_item; endclass
  class tref_box #(type T = int); endclass
  localparam int tref_w = 8;
endpackage
