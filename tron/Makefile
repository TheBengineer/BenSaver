# Builds tron_web (the BenSaver scene binary) against raylib. Point RAYLIB at the prefix where
# you installed it (headers in include/, library in lib/). Default: ~/.local
CC      ?= gcc
RAYLIB  ?= $(HOME)/.local
CFLAGS  ?= -O2 -Wall -Wextra -std=c11
CFLAGS  += -I$(RAYLIB)/include
LDFLAGS += -L$(RAYLIB)/lib
LDLIBS  += -lraylib -lGL -lm -lpthread -ldl -lrt -lX11

SRCS = main.c scene_tron.c scene_turing.c scene_life.c scene_grid.c
HDRS = scene.h

tron_web: $(SRCS) $(HDRS)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS) $(LDLIBS)

clean:
	rm -f tron_web

.PHONY: clean
