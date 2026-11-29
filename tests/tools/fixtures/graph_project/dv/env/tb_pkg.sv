package tb_pkg;
  import uvm_pkg::*;

  class bus_item extends uvm_sequence_item;
    rand bit [7:0] a, b;
  endclass

  class bus_cfg extends uvm_object;
    virtual bus_if vif;
  endclass

  class bus_driver extends uvm_driver #(bus_item);
    virtual bus_if vif;
  endclass

  class bus_monitor extends uvm_monitor;
    virtual bus_if vif;
    uvm_analysis_port #(bus_item) ap;
  endclass

  class bus_sequencer extends uvm_sequencer #(bus_item);
  endclass

  class bus_agent extends uvm_agent;
    bus_driver    drv;
    bus_monitor   mon;
    bus_sequencer sqr;
    bus_cfg       cfg;
  endclass

  class top_env extends uvm_env;
    bus_agent agents[2];
  endclass

  class add_seq extends uvm_sequence #(bus_item);
    bus_item      req;
    bus_sequencer p_sequencer;   // a handle, not a part
  endclass

  class base_test extends uvm_test;
    top_env env;
    add_seq seq;
  endclass

  class smoke_test extends base_test;
  endclass

  // Not UVM at all.
  class scratch_counter;
    int n;
  endclass
endpackage
