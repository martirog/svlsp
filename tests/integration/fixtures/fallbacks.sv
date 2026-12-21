class fb_bag; function int size(); return 0; endfunction endclass
class fb_a; int fb_cnt; endclass
class fb_b; int fb_cnt; endclass
module fb_top;
  int q[$]; fb_a a; fb_b b; fb_unknown_t h; int n;
  initial begin
    n = q.size(); q.insert(0, 1); $display("%0d", n);
    a.fb_cnt = 1; b.fb_cnt = 2; h.fb_cnt = 3;
  end
endmodule
