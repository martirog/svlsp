// Fixture for test_87_coverage_options.sh (plan.md §6.72). The probes sit in a never-defined `ifdef.
module covopt_m(input logic clk);
  int covopt_v;
  covergroup covopt_g @(posedge clk);
    option.bogus = 1;
    covopt_cp : coverpoint covopt_v {
      option.at_least = 2;
`ifdef SVLSP_TEST_PROBES
      option.
`endif
    }
  endgroup
  covopt_g covopt_gi = new;
  initial begin
`ifdef SVLSP_TEST_PROBES
    covopt_gi.option.
`endif
  end
endmodule
