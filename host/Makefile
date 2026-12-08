REPO_ROOT := $(abspath ..)
TARGETS := xfb.host.elf ptcctl.host.elf

LDLIBS ?=
LDLIBS += -lX11 -lXext

COMMON_OBJS = $(shell find $(REPO_ROOT) -type f -name '*.host.o' -not -path '*/host/*' -not -path '*/tests/*')
COMMON_OBJS += $(REPO_ROOT)/host/ptclink.host.o $(REPO_ROOT)/host/showdir.host.o $(REPO_ROOT)/host/xtouch.host.o $(REPO_ROOT)/host/vizout.host.o

include $(REPO_ROOT)/scripts/Makefile.gcc
include $(REPO_ROOT)/scripts/Makefile.ld

all: $(TARGETS)

clean:
	rm -f $(TARGETS) $(COMMON_OBJS) ptclink.host.o showdir.host.o xtouch.host.o vizout.host.o
