CFLAGS ?= -O2 -Wall -Wextra -Werror
LIB := $(DESTDIR)/usr/lib/systemd

pebble-shim.so: pebble-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -fPIC -o $@ $<

.PHONY: install
install: pebble-shim.so
	install -D -m 644 pebble-shim.so $(LIB)/pebble-shim.so
	install -D -m 644 10-pebble.conf $(LIB)/system/init.scope.d/10-pebble.conf
