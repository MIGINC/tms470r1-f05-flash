CC      ?= gcc
CFLAGS  ?= -std=c99 -Wall -Wextra -Werror -O1 -g -I../src -I../stub -I.
BINDIR  := build

TESTS := test_layout test_plan test_parts test_keys test_psa test_stub_logic

.PHONY: all check clean
all: $(addprefix $(BINDIR)/,$(TESTS)) $(BINDIR)/psa_ff_map

$(BINDIR):
	mkdir -p $(BINDIR)

$(BINDIR)/test_layout: test_layout.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

$(BINDIR)/test_plan: test_plan.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

$(BINDIR)/test_keys: test_keys.c ../src/tms470r1f05_keys.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

$(BINDIR)/test_parts: test_parts.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

$(BINDIR)/test_psa: test_psa.c ../src/tms470r1f05_psa.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

$(BINDIR)/test_stub_logic: test_stub_logic.c ../stub/f05_logic.c ../src/tms470r1f05_psa.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

# Synthetic PSA fixtures: xorshift32 patterns, no device content.
PATTERNS := $(BINDIR)/pattern_f05a0001_1000.bin $(BINDIR)/pattern_f05a0002_4000.bin
$(BINDIR)/pattern_%.bin: ../tools/gen_pattern.py | $(BINDIR)
	python3 ../tools/gen_pattern.py $(word 1,$(subst _, ,$*)) 0x$(word 2,$(subst _, ,$*)) $@

# Not a test: prints the all-0xFF sector map so smoke_dummy.sh can compare
# the driver's psa_file output against this same host implementation.
$(BINDIR)/psa_ff_map: psa_ff_map.c ../src/tms470r1f05_psa.c ../src/tms470r1f05_layout.c | $(BINDIR)
	$(CC) $(CFLAGS) -o $@ $^

check: all $(PATTERNS)
	@rc=0; for t in $(TESTS); do \
		echo "== $$t"; ./$(BINDIR)/$$t || rc=1; \
	done; \
	echo "== test_gen_stub_inc"; python3 test_gen_stub_inc.py || rc=1; \
	echo "== lint_citations"; python3 lint_citations.py --self-test || rc=1; \
	python3 lint_citations.py || rc=1; \
	exit $$rc

clean:
	rm -rf $(BINDIR)
