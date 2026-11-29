// A stand-in for UVM's class tree, enough for the roles (not the real library).
package uvm_pkg;
  virtual class uvm_void; endclass
  class uvm_object extends uvm_void; endclass
  class uvm_report_object extends uvm_object; endclass
  class uvm_component extends uvm_report_object; endclass
  class uvm_test extends uvm_component; endclass
  class uvm_env extends uvm_component; endclass
  class uvm_agent extends uvm_component; endclass
  class uvm_driver #(type REQ = uvm_object) extends uvm_component; endclass
  class uvm_monitor extends uvm_component; endclass
  class uvm_sequencer #(type REQ = uvm_object) extends uvm_component; endclass
  class uvm_transaction extends uvm_object; endclass
  class uvm_sequence_item extends uvm_transaction; endclass
  class uvm_sequence_base extends uvm_sequence_item; endclass
  class uvm_sequence #(type REQ = uvm_sequence_item) extends uvm_sequence_base; endclass
  class uvm_analysis_port #(type T = int) extends uvm_object; endclass
endpackage
