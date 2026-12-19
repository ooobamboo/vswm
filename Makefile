CC      ?= cc
CFLAGS  ?= -std=c99 -pedantic -D_POSIX_C_SOURCE=200809L -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
DEBUG   ?= 0
ifeq ($(DEBUG),1)
CFLAGS  += -DVSWM_CHECK -g
endif
LDLIBS   = -lX11 -lXinerama
PREFIX  ?= /usr/local

all: vswm

vswm: FORCE vswm.c util.c util.h config.h
	$(CC) $(CFLAGS) -o $@ vswm.c util.c $(LDLIBS)

config.h:
	cp config.def.h $@

FORCE:

clean:
	rm -f vswm *.o

install: all
	install -Dm755 vswm $(DESTDIR)$(PREFIX)/bin/vswm

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/vswm

.PHONY: all clean install uninstall FORCE
