// Fixture for test_71_document_highlight.sh (plan.md §6.51).
class dhl_counter;
  int dhl_count;
  function void dhl_inc();
    int dhl_tmp;
    dhl_tmp = dhl_count;
    this.dhl_count = dhl_tmp + 1;
  endfunction
  function void dhl_dec();
    int dhl_tmp;
    dhl_tmp = 1;
  endfunction
endclass
