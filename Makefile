VERSION = 5.4
PREFIX  = /usr/local
X11INC  = /usr/X11R6/include
X11LIB  = /usr/X11R6/lib
XINERAMALIBS  = -lXinerama
XINERAMAFLAGS = -DXINERAMA
FREETYPELIBS  = -lfontconfig -lXft
FREETYPEINC   = /usr/include/freetype2
INCS   = -I$(X11INC) -I$(FREETYPEINC)
LIBS   = -L$(X11LIB) -lX11 $(XINERAMALIBS) $(FREETYPELIBS)
CPPFLAGS = -D_DEFAULT_SOURCE -D_BSD_SOURCE -D_XOPEN_SOURCE=700 -D_POSIX_C_SOURCE=200809L -DVERSION=\"$(VERSION)\" $(XINERAMAFLAGS)
CFLAGS   = -std=c99 -pedantic -Wall -Os $(INCS) $(CPPFLAGS)
LDFLAGS  = $(LIBS)
CC = cc

all: fimenu

fimenu: fimenu.c
	$(CC) $(CFLAGS) -o $@ fimenu.c $(LDFLAGS)

clean:
	rm -f fimenu

install: all
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp -f fimenu $(DESTDIR)$(PREFIX)/bin
	chmod 755 $(DESTDIR)$(PREFIX)/bin/fimenu

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/fimenu

.PHONY: all clean install uninstall
