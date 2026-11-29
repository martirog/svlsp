module tb_top;
  import uvm_pkg::*;
  import tb_pkg::*;
  logic clk;
  bus_if bus (.clk(clk));
  core dut (.clk(clk), .a(bus.a), .b(bus.b), .y(bus.y));
endmodule
