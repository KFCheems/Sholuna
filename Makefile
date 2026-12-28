CC = gcc
PKGS = gtk+-3.0 gdk-x11-3.0 cairo cairo-pdf cairo-svg pangocairo libpng zlib sqlite3 x11 xext xfixes xrandr xcomposite xtst xi ayatana-appindicator3-0.1 atspi-2

CFLAGS = -O3 -flto=auto -fno-plt -fomit-frame-pointer -s -Wall -Wextra -Wno-unused-parameter -std=gnu11 $(shell pkg-config --cflags $(PKGS))
LDFLAGS = $(shell pkg-config --libs $(PKGS)) -lm -lpthread -ldl

SRCS = \
	src/theme.c \
	src/config.c \
	src/simd.c \
	src/index.c \
	src/actions.c \
	src/hotkey.c \
	src/capture.c \
	src/detect.c \
	src/png_io.c \
	src/clipboard.c \
	src/qr.c \
	src/annotate.c \
	src/ocr.c \
	src/ai_vision.c \
	src/translate.c \
	src/diff.c \
	src/workspace.c \
	src/watch.c \
	src/overlay.c \
	src/pin.c \
	src/longshot.c \
	src/recorder.c \
	src/gallery.c \
	src/tray.c \
	src/main.c

TARGET = sholuna
PREFIX ?= $(HOME)/.local
BINDIR = $(PREFIX)/bin
DATADIR = $(PREFIX)/share

.PHONY: all install test clean

all: $(TARGET)

$(TARGET): $(SRCS) src/sholuna.h
	$(CC) $(CFLAGS) $(SRCS) -o $(TARGET) $(LDFLAGS)

install: $(TARGET)
	install -d $(BINDIR)
	install -m 0755 $(TARGET) $(BINDIR)/$(TARGET)
	install -d $(DATADIR)/icons/hicolor/scalable/apps $(DATADIR)/applications
	install -m 0644 assets/sholuna.svg $(DATADIR)/icons/hicolor/scalable/apps/sholuna.svg
	install -m 0644 assets/sholuna.desktop $(DATADIR)/applications/sholuna.desktop

test: $(TARGET)
	./$(TARGET) --self-test

clean:
	rm -f $(TARGET)
