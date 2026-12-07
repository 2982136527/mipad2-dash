CC ?= cc
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
PREFIX ?= /usr/local
DESTDIR ?=
CFLAGS ?= -O2 -Wall -Wextra
CPPFLAGS ?=
LDFLAGS ?=
PACKAGES = libdrm egl glesv2 gbm freetype2 libjpeg libpng zlib
TARGET = mipad-gpu-dash
HEADERS = $(wildcard src/*.h)

all: $(TARGET)

check-build:
	$(PYTHON) -I scripts/doctor.py --build

$(TARGET): src/mipad-gpu-dash.c $(HEADERS) | check-build
	$(CC) $(CPPFLAGS) $(CFLAGS) $$($(PKG_CONFIG) --cflags $(PACKAGES)) -o $@ $< $(LDFLAGS) $$($(PKG_CONFIG) --libs $(PACKAGES)) -lpthread -lm

.build:
	mkdir -p $@

.build/test-input: tests/test-input.c src/mipad-input.h | .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -o $@ $< -lm

.build/test-perf: tests/test-perf.c src/mipad-perf.h | .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -D_POSIX_C_SOURCE=200809L -o $@ $< -lm

.build/test-config: tests/test-config.c src/mipad-config.h | .build
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -D_POSIX_C_SOURCE=200809L -o $@ $< -lm

test: .build/test-input .build/test-perf .build/test-config
	.build/test-input
	.build/test-perf
	.build/test-config
	$(PYTHON) -I -m unittest discover -s tests -p 'test_*.py' -v

check-public:
	$(PYTHON) -I scripts/check-public.py

check: test check-public

install:
	$(PYTHON) -I scripts/install.py --prefix "$(PREFIX)" --destdir "$(DESTDIR)"

uninstall:
	$(PYTHON) -I scripts/install.py --uninstall --prefix "$(PREFIX)" --destdir "$(DESTDIR)"

clean:
	rm -f $(TARGET)
	rm -rf .build

.PHONY: all check-build test check-public check install uninstall clean
