TOP_DIR=../..
MODULE_NAME=lvfix
MODULE_OBJS=lvfix.o

# ID buildu = `git describe` (stejny prikaz jako tools/deploy_manifest.sh => tag v logu sedi na deploy_history).
# Postup: commit -> tag -> make. Pri zmene ID (novy tag/commit, -dirty) se lvfix.o preklada znovu (.build_id).
LVFIX_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -DLVFIX_BUILD='"$(LVFIX_BUILD)"'
$(shell echo '$(LVFIX_BUILD)' | cmp -s - .build_id || echo '$(LVFIX_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

# appended intro table: data after the ELF end (TCC loads the .mo by sections => never read at load); .tab marker = appended exactly once per link
all:: lvfix.mo.tab
lvfix.sym: lvfix.mo.tab   # pred .sym/.dep (.dep pada na python2 a make dal nepokracuje)
lvfix.mo.tab: lvfix.mo lvfix_tab.bin
	cat lvfix_tab.bin >> lvfix.mo && touch $@

lvfix.o: .build_id
