REPO_ROOT := $(abspath ..)
include $(REPO_ROOT)/scripts/Makefile.gcc

# Lua 5.4.7 (src/, see README.md) and the PTC port (port/), built for both
# platforms like every other module. Lua's own sources see only their own
# headers, not the repo's include/ directories. Both sides use the PTC
# configuration (LUA_PTC); the Pi also drops files and libc (LUA_PTC_NOFILE).
# No fused multiply-add anywhere: the host must round exactly like the Pi.

LUA_C := $(wildcard src/*.c)
PORT_C := $(wildcard port/*.c)
PORT_S := $(wildcard port/*.S)

OBJS := $(LUA_C:.c=.host.o) $(PORT_C:.c=.host.o)
PIOBJS := $(LUA_C:.c=.pi.o) $(PORT_C:.c=.pi.o) $(PORT_S:.S=.pi.o)

LUA_COMMON := -O2 -std=gnu99 -ffp-contract=off -DLUA_PTC $(DEPFLAGS)
LUA_PI := $(LUA_COMMON) -DLUA_PTC_NOFILE -DPLATFORM=1 -mcpu=arm1176jzf-s -mno-unaligned-access \
          -ffreestanding -nostdlib
LUA_HOST := $(LUA_COMMON) -DPLATFORM=2

src/%.pi.o: src/%.c
	$(PICC) $(LUA_PI) -Isrc -c $< -o $@

src/%.host.o: src/%.c
	$(CC) $(LUA_HOST) -Isrc -c $< -o $@

port/%.pi.o: port/%.c
	$(PICC) $(LUA_PI) -Wall -Isrc $(LIB_I) -c $< -o $@

port/%.host.o: port/%.c
	$(CC) $(LUA_HOST) -Wall -Isrc $(LIB_I) -c $< -o $@

port/%.pi.o: port/%.S
	$(PICC) $(LUA_PI) -c $< -o $@

all: $(PIOBJS) $(OBJS)

clean:
	rm -f $(OBJS) $(PIOBJS) src/*.d port/*.d

.PHONY: all clean
