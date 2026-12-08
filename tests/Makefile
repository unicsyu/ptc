REPO_ROOT := $(abspath ..)
TARGETS := serialization.host.elf ptcscript.host.elf guishot.host.elf linktest.host.elf luatest.host.elf fxtest.host.elf surftest.host.elf fxrun.host.elf mkshow.host.elf showrun.host.elf

LDLIBS ?= -lm

COMMON_OBJS = $(shell find $(REPO_ROOT) -type f -name '*.host.o' -not -path '*/host/*' -not -path '*/tests/*')

include $(REPO_ROOT)/scripts/Makefile.gcc
include $(REPO_ROOT)/scripts/Makefile.ld

all: $(TARGETS)

check: all
	./serialization.host.elf
	./ptcscript.host.elf scripts/*.ptc
	./linktest.host.elf
	./luatest.host.elf
	./fxtest.host.elf
	./surftest.host.elf
	mkdir -p shots && ./guishot.host.elf scripts/demo.shot shots

shots: guishot.host.elf
	mkdir -p shots && ./guishot.host.elf scripts/demo.shot shots

clean:
	rm -f $(TARGETS) $(COMMON_OBJS) *.host.o *.host.d
	rm -rf shots

.PHONY: all check clean shots
