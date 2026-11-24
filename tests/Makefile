REPO_ROOT := $(abspath ..)
TARGETS := serialization.host.elf ptcscript.host.elf

LDLIBS ?=

COMMON_OBJS = $(shell find $(REPO_ROOT) -type f -name '*.host.o' -not -path '*/host/*' -not -path '*/tests/*')

include $(REPO_ROOT)/scripts/Makefile.gcc
include $(REPO_ROOT)/scripts/Makefile.ld

all: $(TARGETS)

check: all
	./serialization.host.elf
	./ptcscript.host.elf scripts/*.ptc

clean:
	rm -f $(TARGETS) $(COMMON_OBJS)

.PHONY: all check clean
