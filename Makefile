# Top-level Makefile for svlsp
#
# Documentation targets use pandoc to render Markdown to HTML and PDF.
# C++ build is delegated to CMake (see CMakeLists.txt).

PANDOC     := pandoc
PANDOC_CSS := docs/style.css

MD_SOURCES := plan.md $(wildcard docs/*.md docs/**/*.md)

HTML_OUT   := $(patsubst %.md, build/docs/%.html, $(MD_SOURCES))
PDF_OUT    := $(patsubst %.md, build/docs/%.pdf,  $(MD_SOURCES))

# ---------------------------------------------------------------------------
# Documentation
# ---------------------------------------------------------------------------

.PHONY: docs docs-html docs-pdf

docs: docs-html docs-pdf

docs-html: $(HTML_OUT)

docs-pdf: $(PDF_OUT)

build/docs/%.html: %.md
	@mkdir -p $(dir $@)
	$(PANDOC) --standalone --toc \
	    $(if $(wildcard $(PANDOC_CSS)),--css $(PANDOC_CSS),) \
	    -f markdown -t html5 \
	    -o $@ $<

build/docs/%.pdf: %.md
	@mkdir -p $(dir $@)
	$(PANDOC) --standalone --toc \
	    -f markdown \
	    -o $@ $< \
	    --pdf-engine=xelatex \
	    $(or $(shell which xelatex > /dev/null 2>&1 && echo ""), \
	         --pdf-engine=wkhtmltopdf 2>/dev/null || true)

# ---------------------------------------------------------------------------
# C++ build (delegates to CMake)
# ---------------------------------------------------------------------------

.PHONY: configure build clean

# A fresh build directory gets a C++20 compiler from tools/find-cxx20.sh
# (honours CXX/CC); an existing one keeps the compiler it was configured with.
configure:
	@if [ -f build/debug/CMakeCache.txt ]; then \
	  cmake --preset debug; \
	else \
	  args="$$(tools/find-cxx20.sh)" || exit 1; \
	  cmake --preset debug $$args; \
	fi

build: configure
	cmake --build --preset debug

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

.PHONY: test test-unit test-integration test-tools test-integration-uvm perf-lsp perf-check perf-baseline perf-emacs perf-refresh

test: test-unit test-integration

test-unit: build
	./build/debug/unit_tests
	./build/debug/lib/svfront/svfront_tests

test-integration:
	bash tools/emacs-test-daemon.sh

# The external DB reader, tools/svlsp_graph.py (plan.md §6.20).
test-tools: build
	SVLSP_BIN=$(CURDIR)/build/release/svlsp python3 tests/tools/test_svlsp_graph.py -v

# Opt-in: completion against the full UVM library DB (needs SVLSP_UVM_DB or
# the default corpus uvm.db; see tests/integration/uvm_corpus/uvm_completion.sh).
# Profile with SVLSP_BIN=build/release/svlsp.
test-integration-uvm:
	bash tools/emacs-test-daemon.sh tests/integration/uvm_corpus/uvm_completion.sh

# Opt-in latency benchmarks (tests/perf/README.md), against the release
# build by default. SCENARIO=uvm (needs the UVM library DB) or small.
SCENARIO ?= uvm
PERF_SVLSP ?= $(CURDIR)/build/release/svlsp

perf-lsp:
	python3 tools/lsp_perf.py tests/perf/$(SCENARIO).json --server $(PERF_SVLSP) $(PERF_ARGS)

# Regression check for a review: each scenario against its baseline in
# tests/perf/baselines/ (timings from this machine; memory anywhere).
# Refresh a baseline with `make perf-baseline SCENARIO=...` on the
# reviewed base commit. PERF_SCENARIOS=uvm_src adds the live UVM compile.
PERF_SCENARIOS ?= small uvm
perf-check:
	@rc=0; for s in $(PERF_SCENARIOS); do \
	  python3 tools/lsp_perf.py tests/perf/$$s.json --server $(PERF_SVLSP) \
	    --baseline tests/perf/baselines/$$s.json $(PERF_ARGS) || rc=1; \
	done; exit $$rc

perf-baseline:
	python3 tools/lsp_perf.py tests/perf/$(SCENARIO).json --server $(PERF_SVLSP) \
	  --json tests/perf/baselines/$(SCENARIO).json $(PERF_ARGS)

perf-emacs:
	SVLSP_BIN=$(PERF_SVLSP) SVLSP_PERF_SCENARIO=$(SCENARIO) \
		bash tools/emacs-test-daemon.sh tests/perf/emacs_perf.sh

# How a project DB keeps up with edits and branch switches (`--build-db`
# reruns, each checked against a fresh build; plan.md §6.34 S0).
# WORKLOAD=gen (generated, ~2 min) or uvm (the UVM tags, ~10 min).
WORKLOAD ?= gen
perf-refresh:
	python3 tools/refresh_perf.py $(WORKLOAD) --server $(PERF_SVLSP) $(PERF_ARGS)

# ---------------------------------------------------------------------------
# Housekeeping
# ---------------------------------------------------------------------------

.PHONY: clean-docs clean

clean-docs:
	rm -rf build/docs

clean: clean-docs
	rm -rf build/
