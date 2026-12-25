# SPDX-License-Identifier: GPL-2.0-only
CC ?= cc
CFLAGS ?= -O2 -g
CPPFLAGS += -I../src -DGS_USERSPACE_G7_WHITE $(shell pkg-config --cflags libusb-1.0)
WARN = -std=gnu11 -Wall -Wextra -Werror
LDLIBS += $(shell pkg-config --libs libusb-1.0)
OUT = ../build/userspace
COMMON = edge.c session.c ../src/gs_protocol.c ../src/gs_runtime.c ../src/gs_startup.c
HEADERS = bridge.h $(wildcard ../src/*.h) ../include/uapi/gs_native.h

all: $(OUT)/gs-user
$(OUT):
	mkdir -p $@
$(OUT)/gs-user: main.c $(COMMON) $(HEADERS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@
$(OUT)/capture.h: test-capture.py ../fixtures/startup-capture.json | $(OUT)
	python3 $^ > $@.tmp
	mv $@.tmp $@
$(OUT)/test: test.c $(COMMON) $(HEADERS) $(OUT)/capture.h | $(OUT)
	$(CC) $(CPPFLAGS) -I$(OUT) $(CFLAGS) $(WARN) $(filter %.c,$^) $(LDFLAGS) $(LDLIBS) -o $@
test: all $(OUT)/test
	$(OUT)/test
	$(OUT)/gs-user --help
.PHONY: all test

sdl-check: $(OUT)/sdl-check
$(OUT)/sdl-check: sdl-check.c | $(OUT)
	$(CC) $(CFLAGS) $(WARN) $< $(LDFLAGS) $(shell pkg-config --cflags --libs sdl3) -o $@
.PHONY: sdl-check
