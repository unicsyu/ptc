# The stage preview: a plain Linux program (SDL2 + OpenGL 3.3 + GLEW), kept
# out of the module build. Its object is ptcviz.o, not *.host.o, so host.elf's
# link (every *.host.o in the repo) never picks it up.
CC := gcc
CFLAGS := -O2 -Wall -std=gnu99 $(shell sdl2-config --cflags)
LDLIBS := $(shell sdl2-config --libs) -lGLEW -lGL -lm

all: ptcviz

ptcviz: ptcviz.c vizproto.h ../gui/include/font.h
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

clean:
	rm -f ptcviz
