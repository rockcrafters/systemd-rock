CFLAGS ?= -O2 -Wall -Wextra -Werror
LIB := $(DESTDIR)/usr/lib/systemd

# rockcraft's make plugin builds this before install, so a failing test stops the pack
.PHONY: all
all: pebble-shim.so test

pebble-shim.so: pebble-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -fPIC -o $@ $<

# export test-shim's mock symbols so the preloaded shim calls them instead of libc
test-shim: test-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -rdynamic -o $@ $<

.PHONY: test
test: pebble-shim.so test-shim
	./test-shim

.PHONY: install
install: pebble-shim.so
	install -D -m 644 pebble-shim.so $(LIB)/pebble-shim.so
	install -D -m 644 10-pebble.conf $(LIB)/system/init.scope.d/10-pebble.conf
