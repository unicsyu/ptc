REPO_ROOT := $(abspath ..)
TARGETS := main.bin

# Cue-driven engine test, the fixture channel prober, and the other probes
# (uarttest, sdtest, luatest). Each has its own
# notmain(), links against the same COMMON_PIOBJS as main.bin, and both are
# kept out of `all` so the default build and the top-level Makefile still
# produce main.bin only.
TEST_TARGETS := enginetest.bin findchan.bin uarttest.bin sdtest.bin luatest.bin

LDLIBS ?=

# Find all .c files recursively
SRCC := $(shell find $(REPO_ROOT)/pos/src -name '*.c')
SRCS := $(shell find $(REPO_ROOT)/pos/src -name '*.S')

PIOBJS := $(SRCC:.c=.pi.o)
PIOBJS += $(SRCS:.S=.pi.o)

COMMON_PIOBJS = $(shell find $(REPO_ROOT) -type f -name '*.pi.o' -not -path '*/pos/*' -not -path '*/lua/*')
# Lua (lua/) is linked only into binaries that use it, so main.bin stays small
# (and quick to load) until the engine runs scripts.
LUA_PIOBJS = $(shell find $(REPO_ROOT)/lua -type f -name '*.pi.o')
luatest.bin: COMMON_PIOBJS += $(LUA_PIOBJS)
COMMON_PIOBJS += $(PIOBJS)

include $(REPO_ROOT)/scripts/Makefile.gcc
include $(REPO_ROOT)/scripts/Makefile.ld

all: $(TARGETS) $(PIOBJS)

enginetest: enginetest.bin

findchan: findchan.bin

uarttest: uarttest.bin

sdtest: sdtest.bin

luatest: luatest.bin

clean:
	rm -f $(TARGETS) $(TEST_TARGETS) $(COMMON_PIOBJS)
	rm -f main.pi.o main.pi.elf main.list
	rm -f enginetest.pi.o enginetest.pi.elf enginetest.list
	rm -f findchan.pi.o findchan.pi.elf findchan.list
	rm -f uarttest.pi.o uarttest.pi.elf uarttest.list
	rm -f sdtest.pi.o sdtest.pi.elf sdtest.list
	rm -f luatest.pi.o luatest.pi.elf luatest.list

.PHONY: all clean enginetest findchan uarttest sdtest luatest
