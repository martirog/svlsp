// Fixture for test_75_type_definition.sh (plan.md §6.59).
class tdef_item; endclass
class tdef_ext;
  extern function void tdef_go();
endclass
function void tdef_ext::tdef_go();
endfunction
module tdef_m;
  tdef_item tdef_q[$];
  initial tdef_q.push_back(null);
endmodule
