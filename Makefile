
REPO_ROOT := $(abspath .)

all: host.elf main.bin

.PHONY: viz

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