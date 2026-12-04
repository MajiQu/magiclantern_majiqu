TOP_DIR=../..
MODULE_NAME=lvfix
MODULE_OBJS=lvfix.o

# Build ID = `git describe` (the same command as the deploy manifest, so the ID in the log matches the deployed tag).
# Commit and tag before make. When the ID changes (new tag/commit, -dirty), lvfix.o is rebuilt (.build_id).
LVFIX_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVFIX_BUILD='"$(LVFIX_BUILD)"'
MODULE_CFLAGS += -Werror=incompatible-pointer-types   # a stale generated lvfix_dst.h (kitgen.py gen not rerun) must fail the build (FX884: uk_cfg_tab [11] vs 10 entries => kit read past the end)
$(shell echo '$(LVFIX_BUILD)' | cmp -s - .build_id || echo '$(LVFIX_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

# appended intro table: data after the ELF end (TCC loads the .mo by sections => never read at load); .tab marker = appended exactly once per link
all:: lvfix.mo.tab
lvfix.sym: lvfix.mo.tab   # before .sym/.dep (the .dep step fails with python2 and make does not continue)
lvfix.mo.tab: lvfix.mo lvfix_tab.bin
	cat lvfix_tab.bin >> lvfix.mo && touch $@

lvfix.o: .build_id
