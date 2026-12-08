
REPO_ROOT := $(abspath .)

all: host.elf main.bin

.PHONY: viz show

deps:
	$(MAKE) -C $(REPO_ROOT)/lib
	$(MAKE) -C $(REPO_ROOT)/gui
	$(MAKE) -C $(REPO_ROOT)/engine
	$(MAKE) -C $(REPO_ROOT)/lua
	$(MAKE) -C $(REPO_ROOT)/pos

$(REPO_ROOT)/host/xfb.host.elf: deps
	$(MAKE) -C $(REPO_ROOT)/host

host.elf: $(REPO_ROOT)/host/xfb.host.elf
	cp $< $@

main.bin: $(REPO_ROOT)/pos/main.bin
	cp $< $@

# the stage preview (needs SDL2, GLEW, OpenGL 3.3); not part of `all`
viz:
	$(MAKE) -C $(REPO_ROOT)/viz

pi:
	$(MAKE) -C $(REPO_ROOT)/pos

# the final's show file, compiled from the setup scripts (rig, effects, cues),
# saved at SHOW_BPM (the DJ plays the set at about 128); load it with S$(SHOW_SLOT). Not part of `all`; needs the host objects (make).
SHOW_SLOT ?= 20
SHOW_BPM ?= 128
SHOW_SRC := setups/final.cmd setups/show.cmd
show:
	$(MAKE) -C $(REPO_ROOT)/tests mkshow.host.elf
	$(REPO_ROOT)/tests/mkshow.host.elf --bpm $(SHOW_BPM) $(REPO_ROOT)/shows/SHOW$(SHOW_SLOT).PTC $(addprefix $(REPO_ROOT)/,$(SHOW_SRC))

clean:
	$(MAKE) -C $(REPO_ROOT)/lib clean
	$(MAKE) -C $(REPO_ROOT)/gui clean
	$(MAKE) -C $(REPO_ROOT)/host clean
	$(MAKE) -C $(REPO_ROOT)/pos clean
	$(MAKE) -C $(REPO_ROOT)/engine clean
	$(MAKE) -C $(REPO_ROOT)/lua clean
	$(MAKE) -C $(REPO_ROOT)/tests clean # its objects too: the .d files below go, so they'd never rebuild
	$(MAKE) -C $(REPO_ROOT)/viz clean
	rm -f host.elf
	find $(REPO_ROOT) -name '*.d' -not -path '*/.git/*' -delete