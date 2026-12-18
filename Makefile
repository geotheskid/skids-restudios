# #1 Skids ReStudios. Needs only a C compiler. Runtime needs curl, tar, zstd.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
LDFLAGS += -s
PREFIX  ?= $(HOME)/.local
ICONDIR ?= $(HOME)/.local/share/icons/hicolor
SIZES   := 16 22 24 32 48 64 128 256 512

restudio: src/restudio.c src/icon_svg.h
	$(CC) $(CFLAGS) -o $@ src/restudio.c $(LDFLAGS)

# Regenerate the embedded logo and the PNG sizes after editing brand/restudios-icon.svg
icon:
	python3 tools/embed-icon.py brand/restudios-icon.svg src/icon_svg.h
	for s in $(SIZES); do rsvg-convert -w $$s -h $$s brand/restudios-icon.svg -o brand/icons/$${s}x$${s}.png; done

install: restudio
	install -Dm755 restudio $(PREFIX)/bin/restudio
	for s in $(SIZES); do install -Dm644 brand/icons/$${s}x$${s}.png $(ICONDIR)/$${s}x$${s}/apps/skids-restudios.png; done
	$(PREFIX)/bin/restudio integrate

uninstall:
	-$(PREFIX)/bin/restudio integrate --remove
	rm -f $(PREFIX)/bin/restudio
	for s in $(SIZES); do rm -f $(ICONDIR)/$${s}x$${s}/apps/skids-restudios.png; done

test: restudio
	sh tests/test-mcp-handshake.sh
	sh tests/test-launch-args.sh

clean:
	rm -f restudio

.PHONY: icon install uninstall test clean
