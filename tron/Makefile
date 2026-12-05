# Builds tron_web against raylib. Point RAYLIB at the prefix where you installed it
# (headers in include/, library in lib/). Default: ~/.local
CC      ?= gcc
RAYLIB  ?= $(HOME)/.local
CFLAGS  ?= -O2 -Wall -Wextra -std=c11
CFLAGS  += -I$(RAYLIB)/include
LDFLAGS += -L$(RAYLIB)/lib
LDLIBS  += -lraylib -lGL -lm -lpthread -ldl -lrt -lX11

tron_web: tron_web.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS) $(LDLIBS)

clean:
	rm -f tron_web

.PHONY: clean
