#Makefile for 5D Mark III

MODEL=5D3
FW_VERSION=123

include ../Makefile.platform

#x: clean build_fir

# Complete release package for this camera: core + 13 modules (no development kit), checked and zipped.
#   make release [RELEASE_VERSION=1.0] [RELEASE_OUT=<dir>]   (details: tools/release/build_release.sh)
release:
	bash $(TOP_DIR)/tools/release/build_release.sh

.PHONY: release
