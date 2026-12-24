# st - simple terminal
# See LICENSE file for copyright and license details.
.POSIX:

include config.mk

SRC = st.c x.c boxdraw.c
OBJ = $(SRC:.c=.o)

all: options st

options:
	@echo st build options:
	@echo "CFLAGS  = $(STCFLAGS)"
	@echo "LDFLAGS = $(STLDFLAGS)"
	@echo "CC      = $(CC)"

.c.o:
	$(CC) $(STCFLAGS) -c $<

st.o: config.h st.h win.h
x.o: arg.h config.h st.h win.h st_icon.h
boxdraw.o: config.h st.h boxdraw_data.h

$(OBJ): config.h config.mk colorschemes/tokyonight_day.h \
	colorschemes/tokyonight_moon.h colorschemes/tokyonight_night.h \
	colorschemes/tokyonight_storm.h

st: $(OBJ)
	$(CC) -o $@ $(OBJ) $(STLDFLAGS)

clean:
	rm -f st $(OBJ) st-$(VERSION).tar.gz

dist: clean
	mkdir -p st-$(VERSION)
	cp -R FAQ LEGACY TODO LICENSE Makefile README config.mk\
		config.h st.info st.1 arg.h st.h win.h st_icon.h boxdraw_data.h\
		colorschemes $(SRC)\
		st-$(VERSION)
	tar -cf - st-$(VERSION) | gzip > st-$(VERSION).tar.gz
	rm -rf st-$(VERSION)

install: st
	mkdir -p $(DESTDIR)$(PREFIX)/bin
	cp -f st $(DESTDIR)$(PREFIX)/bin
	chmod 755 $(DESTDIR)$(PREFIX)/bin/st
	mkdir -p $(DESTDIR)$(MANPREFIX)/man1
	sed "s/VERSION/$(VERSION)/g" < st.1 > $(DESTDIR)$(MANPREFIX)/man1/st.1
	chmod 644 $(DESTDIR)$(MANPREFIX)/man1/st.1
	mkdir -p $(DESTDIR)$(PREFIX)/share/terminfo
	@tmp=$$(mktemp -d "$${TMPDIR:-/tmp}/st-install.XXXXXX") || exit 1; \
	trap 'rm -rf "$$tmp"' 0 1 2 15; \
	sed -n '1,/^#include "config.h"/p' x.c > "$$tmp/probe.c" || exit 1; \
	printf '%s\n' 'int main(void) { return !(osc52 == OSC52_ONLY_COPY || osc52 == OSC52_COPY_PASTE); }' \
		>> "$$tmp/probe.c"; \
	if ! $(CC) -w -I. $(STCFLAGS) -O2 "$$tmp/probe.c" -o "$$tmp/probe.bin"; then \
		echo "failed to build osc52 mode probe" >&2; exit 1; \
	fi; \
	if "$$tmp/probe.bin"; then \
		tic -sx -o $(DESTDIR)$(PREFIX)/share/terminfo st.info; \
	else \
		rc=$$?; \
		if [ "$$rc" -ne 1 ]; then \
			echo "failed to run osc52 mode probe" >&2; exit 1; \
		fi; \
		sed '/^[[:space:]]*Ms=/d' st.info | \
			tic -sx -o $(DESTDIR)$(PREFIX)/share/terminfo -; \
	fi

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/st
	rm -f $(DESTDIR)$(PREFIX)/share/terminfo/s/st
	rm -f $(DESTDIR)$(MANPREFIX)/man1/st.1

.PHONY: all options clean dist install uninstall
