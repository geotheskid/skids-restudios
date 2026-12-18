# #1 Skids ReStudios. Needs a C compiler; the optional home window needs GTK 4.
# Runtime needs curl, tar, zstd.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
LDFLAGS += -s
PREFIX  ?= $(HOME)/.local
ICONDIR ?= $(HOME)/.local/share/icons/hicolor
SIZES   := 16 22 24 32 48 64 128 256 512
# The home window is built when GTK 4 is installed; without it the app goes
# straight into Studio.
HAVE_GTK := $(shell pkg-config --exists gtk4 && echo 1)
ALL      := restudio $(if $(HAVE_GTK),restudio-home)

all: $(ALL)

restudio: src/restudio.c src/icon_svg.h
	$(CC) $(CFLAGS) -o $@ src/restudio.c $(LDFLAGS)

restudio-home: src/home.c
	$(CC) -O2 -pipe -Wall -Wextra -Wno-unused-parameter -o $@ src/home.c $$(pkg-config --cflags --libs gtk4) $(LDFLAGS)

# Regenerate the embedded logo and the PNG sizes after editing brand/restudios-icon.svg
icon:
	python3 tools/embed-icon.py brand/restudios-icon.svg src/icon_svg.h
	for s in $(SIZES); do rsvg-convert -w $$s -h $$s brand/restudios-icon.svg -o brand/icons/$${s}x$${s}.png; done

install: $(ALL)
	install -Dm755 restudio $(PREFIX)/bin/restudio
	if [ -f restudio-home ]; then install -Dm755 restudio-home $(PREFIX)/bin/restudio-home; fi
	for s in $(SIZES); do install -Dm644 brand/icons/$${s}x$${s}.png $(ICONDIR)/$${s}x$${s}/apps/skids-restudios.png; done
	$(PREFIX)/bin/restudio integrate

uninstall:
	-$(PREFIX)/bin/restudio integrate --remove
	rm -f $(PREFIX)/bin/restudio $(PREFIX)/bin/restudio-home
	for s in $(SIZES); do rm -f $(ICONDIR)/$${s}x$${s}/apps/skids-restudios.png; done

test: restudio
	sh tests/test-mcp-handshake.sh
	sh tests/test-launch-args.sh

clean:
	rm -f restudio restudio-home

.PHONY: all icon install uninstall test clean
