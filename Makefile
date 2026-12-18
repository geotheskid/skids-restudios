# #1 Skids ReStudios. Needs only a C compiler. Runtime needs curl, tar, zstd.
CC      ?= cc
CFLAGS  ?= -O2 -pipe
CFLAGS  += -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation
LDFLAGS += -s
PREFIX  ?= $(HOME)/.local

restudio: src/restudio.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: restudio
	install -Dm755 restudio $(PREFIX)/bin/restudio

uninstall:
	rm -f $(PREFIX)/bin/restudio $(HOME)/.local/share/applications/skids-restudios.desktop

test: restudio
	sh tests/test-mcp-handshake.sh

clean:
	rm -f restudio

.PHONY: install uninstall test clean
