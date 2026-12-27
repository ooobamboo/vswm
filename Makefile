CC      ?= cc
CFLAGS  ?= -std=c99 -pedantic -D_POSIX_C_SOURCE=200809L -O2 -Wall -Wextra
INCLUDES = -Isrc
LDLIBS   = -lX11 -lXinerama -lm
PREFIX  ?= /usr/local

SRC = src/client.c src/config.c src/dock.c src/events.c src/float.c \
      src/focus.c src/imove.c src/keybind.c src/layout.c src/main.c \
      src/monitor.c src/mouse.c src/rules.c src/state.c src/util.c \
      src/workspace.c src/x11.c
OBJ = $(SRC:.c=.o)
HDR = src/client.h src/config.h src/dock.h src/events.h src/float.h \
      src/focus.h src/imove.h src/keybind.h src/layout.h src/main.h \
      src/monitor.h src/mouse.h src/rules.h src/state.h src/util.h \
      src/vswm.h src/workspace.h src/x11.h

all: vswm

vswm: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.c $(HDR)
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

debug: clean
	$(MAKE) CFLAGS='$(CFLAGS) -DVSWM_CHECK -g' all

clean:
	rm -f $(OBJ) vswm

install: all
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 vswm $(DESTDIR)$(PREFIX)/bin/vswm
	install -d $(DESTDIR)$(PREFIX)/share/doc/vswm
	install -m 644 config/vswmrc $(DESTDIR)$(PREFIX)/share/doc/vswm/vswmrc.example

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/vswm
	rm -f $(DESTDIR)$(PREFIX)/share/doc/vswm/vswmrc.example

.PHONY: all clean debug install uninstall
