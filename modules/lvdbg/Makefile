TOP_DIR=../..
MODULE_NAME=lvdbg
MODULE_OBJS=lvdbg.o lvdbg_lvfix.o lvdbg_tk2.o lvdbg_zb2.o lvdbg_hf7.o lvdbg_mods.o lvdbg_lvplay.o lvdbg_e80.o   # UK8: lvdbg_lvfix.c = diagnostika presunuta z lvfix (kitgen); TK2: ulohy a CPU za REC; ZB2: sonda zoom bounce; FW1: lvdbg_mods.c = haky produktovych modulu, lvdbg_lvplay.c = logy prehravace (PnnSUM, PLWAIT)

# ID buildu = `git describe` (jako lvfix/ui)
LVDBG_BUILD := $(shell git describe --always --dirty --tags 2>/dev/null || echo dev)
MODULE_CFLAGS += -I../lvfix -I../../src -Wno-comment   # UK8: lvfix_decl.h nese komentare lvfix 1:1
MODULE_CFLAGS += -DLVDBG_BUILD='"$(LVDBG_BUILD)"' -DLVFIX_BUILD='"$(LVDBG_BUILD)"'   # UK8: presunuty kod lvfix pise ID lvfix (tyz git describe)
MODULE_CFLAGS += -Werror=incompatible-pointer-types   # a stale generated lvfix_dst.h (kitgen.py gen not rerun) must fail the build (FX884: uk_cfg_tab [11] vs 10 entries => kit read past the end)
$(shell echo '$(LVDBG_BUILD)' | cmp -s - .build_id || echo '$(LVDBG_BUILD)' > .build_id)

include $(TOP_DIR)/modules/Makefile.modules

lvdbg.o lvdbg_lvfix.o lvdbg_tk2.o lvdbg_zb2.o lvdbg_hf7.o lvdbg_e80.o: .build_id   # UK16: i lvdbg_lvfix.o (FX643 nesl v logu stare ID fx639-dirty — .o se neprelozil)
lvdbg_mods.o lvdbg_lvplay.o: .build_id   # FM1: hlavicky se nesleduji (.dep bez python2) — prelozit s kazdym buildem
lvdbg_lvplay.o: lvdbg_lvplay_fmt.h ../lvplay/lvplay_dlog.h ../lvplay/lvplay_tapi.h
