// RTL: a small design. core instantiates two alus, one in a generate branch.
module alu #(parameter int W = 8) (
  input  logic [W-1:0] a, b,
  output logic [W-1:0] y
);
  assign y = a + b;
endmodule

module core (
  input  logic       clk,
  input  logic [7:0] a, b,
  output logic [7:0] y
);
  logic [7:0] t;
  alu u_alu0 (.a(a), .b(b), .y(t));
  if (1) begin : g_second
    alu u_alu1 (.a(t), .b(b), .y(y));
  end
endmodule

// A library cell nothing instantiates.
module spare_cell (input logic i, output logic o);
  assign o = ~i;
endmodule
