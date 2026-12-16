# SPDX-License-Identifier: MIT
#
# pbgz - parallel BGZF compression and decompression
#
# Top-level Makefile in the spirit of the Linux kernel and busybox Makefiles.
# The actual build is driven by CMake (see CMakeLists.txt and docs/build.md);
# this file only provides the familiar entry points.  Run "make help" for
# targets and variables, and "make V=1" for verbose commands.

V ?= 0
ifeq ($(V),1)
Q =
else
Q = @
endif

NAME       := pbgz
BUILD_DIR  ?= $(if $(O),$(O),build)
JOBS       ?= $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)
PREFIX     ?= /usr/local
DESTDIR    ?=
CMAKE      ?= cmake

# CMake options (defaults match CMakeLists.txt).  Override on the command line
# or in the environment, e.g. "make PBGZ_WITH_ISAL=OFF".  CMAKE_ARGS is passed
# through unchanged for anything not covered here.
PBGZ_NATIVE     ?= OFF
PBGZ_LTO        ?= OFF
PBGZ_WITH_ISAL  ?= ON
PBGZ_FETCH_ISAL ?= ON
PBGZ_MIMALLOC   ?= OFF
PBGZ_SANITIZE   ?= OFF
PBGZ_TSAN       ?= OFF
CMAKE_ARGS      ?=

CMAKE_FLAGS := -DCMAKE_BUILD_TYPE=Release \
	-DPBGZ_NATIVE=$(PBGZ_NATIVE) \
	-DPBGZ_LTO=$(PBGZ_LTO) \
	-DPBGZ_WITH_ISAL=$(PBGZ_WITH_ISAL) \
	-DPBGZ_FETCH_ISAL=$(PBGZ_FETCH_ISAL) \
	-DPBGZ_MIMALLOC=$(PBGZ_MIMALLOC) \
	-DPBGZ_SANITIZE=$(PBGZ_SANITIZE) \
	-DPBGZ_TSAN=$(PBGZ_TSAN) \
	$(CMAKE_ARGS)

SRC_DIR    := $(CURDIR)
OUT_DIR    := $(abspath $(BUILD_DIR))
PROG       := $(OUT_DIR)/$(NAME)
PGO_DIR    := $(OUT_DIR)/pgo
PGO_CORPUS ?= $(OUT_DIR)/pgo-corpus.bin
PGO_TRAIN  := $(OUT_DIR)/pgo-train.gz

# Quiet command tags (kernel/busybox style).  At V=1 the full command is shown
# instead of the short tag.
quiet_cmd_config  =  CONF    $(BUILD_DIR)
      cmd_config  = $(CMAKE) -S $(SRC_DIR) -B $(BUILD_DIR) $(CMAKE_FLAGS)

quiet_cmd_build   =  BUILD   $(BUILD_DIR)/$(NAME)
      cmd_build   = $(CMAKE) --build $(BUILD_DIR) -j $(JOBS)

quiet_cmd_install =  INSTALL $(DESTDIR)$(PREFIX)
      cmd_install = DESTDIR="$(DESTDIR)" $(CMAKE) --install $(BUILD_DIR) \
	--prefix "$(PREFIX)" --component $(NAME)

ifeq ($(V),1)
define run
	$(1)
endef
else
define run
	@echo "  $(2)"
	@$(1)
endef
endif

.PHONY: all build config install pgo clean distclean help

all: build

config:
	$(call run,$(cmd_config),$(quiet_cmd_config))

build: config
	$(call run,$(cmd_build),$(quiet_cmd_build))
	$(Q)$(PROG) --version

install: build
	$(call run,$(cmd_install),$(quiet_cmd_install))

pgo:
	$(Q)echo "  CONF    $(BUILD_DIR) (PGO generate)"
	$(Q)$(CMAKE) -S $(SRC_DIR) -B $(BUILD_DIR) $(CMAKE_FLAGS) \
		-DPBGZ_PGO=generate -DPBGZ_PGO_DIR="$(PGO_DIR)"
	$(Q)echo "  BUILD   $(BUILD_DIR)/$(NAME) (PGO generate)"
	$(Q)$(CMAKE) --build $(BUILD_DIR) -j $(JOBS)
	$(Q)if [ ! -e "$(PGO_CORPUS)" ]; then \
		echo "  GEN     $(PGO_CORPUS)"; \
		mkdir -p "$(dir $(PGO_CORPUS))"; \
		{ yes 'The quick brown fox jumps over the lazy dog. 0123456789' \
			| head -c 33554432 || true; \
		  head -c 33554432 /dev/urandom; } > "$(PGO_CORPUS)"; \
	fi
	$(Q)echo "  TRAIN   $(PGO_CORPUS)"
	$(Q)set -e; \
		"$(PROG)" -T $(JOBS) -6 -c "$(PGO_CORPUS)" > "$(PGO_TRAIN)"; \
		for chunk in 1024 4096 16384; do \
			"$(PROG)" -d -c -T $(JOBS) -b $$chunk "$(PGO_TRAIN)" > /dev/null; \
		done; \
		"$(PROG)" -d -c -T 1 "$(PGO_TRAIN)" > /dev/null; \
		rm -f "$(PGO_TRAIN)"
	$(Q)echo "  CONF    $(BUILD_DIR) (PGO use)"
	$(Q)$(CMAKE) -S $(SRC_DIR) -B $(BUILD_DIR) $(CMAKE_FLAGS) \
		-DPBGZ_PGO=use -DPBGZ_PGO_DIR="$(PGO_DIR)"
	$(Q)echo "  BUILD   $(BUILD_DIR)/$(NAME)"
	$(Q)$(CMAKE) --build $(BUILD_DIR) -j $(JOBS)
	$(Q)$(PROG) --version

clean:
	$(Q)echo "  CLEAN   $(BUILD_DIR)"
	$(Q)rm -rf $(BUILD_DIR)

distclean: clean
	$(Q)rm -f compile_commands.json

help:
	@echo 'pbgz build system (CMake wrapper)'
	@echo ''
	@echo 'Targets:'
	@echo '  all (default)  build $(BUILD_DIR)/$(NAME)'
	@echo '  build          same as all'
	@echo '  install        install to $$DESTDIR$$PREFIX (default /usr/local)'
	@echo '  pgo            two-stage profile-guided build (GCC only)'
	@echo '  clean          remove $(BUILD_DIR)'
	@echo '  distclean      clean, plus compile_commands.json'
	@echo '  help           show this help'
	@echo ''
	@echo 'Variables:'
	@echo '  V=1            show full commands'
	@echo '  BUILD_DIR=dir  build directory (default build; also O=dir)'
	@echo '  JOBS=N         build parallelism (default: CPU count)'
	@echo '  PREFIX=dir     install prefix (default /usr/local)'
	@echo '  DESTDIR=dir    install staging directory'
	@echo '  PBGZ_WITH_ISAL=ON|OFF   use ISA-L for rapidgzip and streaming gzip'
	@echo '  PBGZ_FETCH_ISAL=ON|OFF  allow fetching ISA-L if no system copy'
	@echo '  PBGZ_NATIVE=ON|OFF      -march=native -mtune=native'
	@echo '  PBGZ_LTO=ON|OFF         interprocedural optimization'
	@echo '  PBGZ_MIMALLOC=ON|OFF    link mimalloc as the allocator'
	@echo '  PBGZ_SANITIZE=ON|OFF    AddressSanitizer + UBSan'
	@echo '  PBGZ_TSAN=ON|OFF        ThreadSanitizer'
	@echo '  PGO_CORPUS=file         training corpus for "make pgo"'
	@echo '  CMAKE_ARGS="..."        extra CMake arguments'
