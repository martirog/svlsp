// plan.md §6.49: completion inside with blocks, constraints and assertions.
`define wc_send(OBJ, CONS={}) if (!OBJ.randomize() with CONS) $error("rand");
`define wc_do_with(OBJ, CONS) `wc_send(OBJ, CONS)
class wc_item;
  rand bit [7:0] wc_addr;
  rand int       wc_len;
  constraint c_wc { wc_len < 8; }
endclass
class wc_seq;
  wc_item wc_req;
  wc_item wc_q[$];
  int     wc_local;
  task body();
    wc_item found[$];
    void'(wc_req.randomize() with { wc_addr < 3; });
    `wc_do_with(wc_req, { wc_len == 2; })
    found = wc_q.find with (item.wc_addr > 0);
  endtask
endclass
module wc_m(input logic clk, input logic wc_sig);
  sequence wc_s(logic wc_aa, int wc_nn);
    @(posedge clk) wc_aa ##[1:wc_nn] wc_sig;
  endsequence
  assert property (@(posedge clk) $rose(wc_sig) |-> wc_s(wc_sig, 2));
endmodule
