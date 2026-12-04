// Fixture for test_66_scope_completion.sh (plan.md §6.44): completion
// after `::`. Each case types over a `// @name` line, asks for
// completion at the end of it, and puts the line back.

package sc_mini_uvm;
  class sc_component;
    function string get_name(); return ""; endfunction
  endclass
  class sc_registry #(type T = sc_component, string Tname = "<unknown>");
    static function T create(string name, sc_component parent); return null; endfunction
  endclass
  class sc_driver #(type REQ = sc_component, type RSP = REQ);
    REQ req;
    RSP rsp;
  endclass
endpackage

package sc_pkg;
  import sc_mini_uvm::*;
  function int sc_helper(); return 0; endfunction
  int sc_pkg_var;

  class ScFactory;
    int sc_inst_field;
    static int sc_static_count;
    local static int sc_local_static;
    static function ScFactory get(); return null; endfunction
    function void sc_method(); endfunction
    extern function void sc_body_done();
    extern function void sc_body_todo();
    extern task sc_run();
  endclass

  function void ScFactory::sc_body_done(); endfunction

  class sc_comp extends sc_component;
    int comp_field;
    typedef sc_registry #(sc_comp, "sc_comp") type_id;
  endclass

  class sc_item extends sc_component;
    int item_field;
  endclass

  class sc_drv extends sc_driver #(sc_item);
    function void run();
      // @drv
    endfunction
  endclass

  // @oob
endpackage

module sc_tb;
  import sc_pkg::*;
  sc_comp c;
  int x;
  initial begin
    // @tb
  end
endmodule
