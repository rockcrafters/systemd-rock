CFLAGS ?= -O2 -Wall -Wextra -Werror
LIB := $(DESTDIR)/usr/lib/systemd

# the make plugin runs this before install, so a failing test fails the pack
.PHONY: all
all: pebble-shim.so test

pebble-shim.so: pebble-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -fPIC -o $@ $<

# -rdynamic, for the shim to find the stand-ins in it
test-shim: test-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -rdynamic -o $@ $<

.PHONY: test
test: pebble-shim.so test-shim
	./test-shim

.PHONY: install
install: pebble-shim.so
	install -D -m 644 pebble-shim.so $(LIB)/pebble-shim.so
	install -D -m 644 10-pebble.conf $(LIB)/system/init.scope.d/10-pebble.conf
