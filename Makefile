CC ?= cc
CFLAGS ?= -O2 -pipe
PKGS = wayland-client wayland-cursor cairo pangocairo glib-2.0 xkbcommon libjpeg
CFLAGS += -pthread -std=gnu11 -Wall -Wextra -Wno-missing-field-initializers -Ibuild $(shell pkg-config --cflags $(PKGS))
LDLIBS = $(shell pkg-config --libs $(PKGS)) -lm
XDG_XML = $(shell pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
LAYER = protocols/wlr-layer-shell-unstable-v1.xml
PREFIX ?= $(HOME)/.local
CONFDIR ?= $(HOME)/.config/quickpaper
OBJ = build/main.o build/core.o build/wallhaven.o build/ui.o build/i18n.o build/layer.o build/xdg.o

all: quickpaper
quickpaper: $(OBJ)
	$(CC) -pthread $(LDFLAGS) -o $@ $^ $(LDLIBS)
build:
	mkdir -p build
build/wlr-layer-shell-unstable-v1-client-protocol.h: $(LAYER) | build
	wayland-scanner client-header $< $@
build/layer.c: $(LAYER) | build
	wayland-scanner private-code $< $@
build/xdg.c: $(XDG_XML) | build
	wayland-scanner private-code $< $@
build/%.o: src/%.c src/qp.h build/wlr-layer-shell-unstable-v1-client-protocol.h | build
	$(CC) $(CFLAGS) -c -o $@ $<
build/%.o: build/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

# la configuration existante n'est jamais écrasée
install: quickpaper
	install -Dm755 quickpaper $(DESTDIR)$(PREFIX)/bin/quickpaper
	install -Dm755 theme.sh $(DESTDIR)$(CONFDIR)/theme.sh
	mkdir -p $(DESTDIR)$(CONFDIR)/lang && install -m644 lang/*.lang $(DESTDIR)$(CONFDIR)/lang/
	test -f $(DESTDIR)$(CONFDIR)/quickpaper.conf || install -Dm644 quickpaper.conf $(DESTDIR)$(CONFDIR)/quickpaper.conf
clean:
	rm -rf build quickpaper
.PHONY: all install clean
