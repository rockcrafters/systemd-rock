CFLAGS ?= -O2 -Wall -Wextra -Werror
LIB := $(DESTDIR)/usr/lib/systemd

# rockcraft's make plugin builds this before install, so a failing test stops the pack
.PHONY: all
all: pid2-shim.so test

pid2-shim.so: pid2-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -shared -fPIC -o $@ $<

# export test-shim's mock symbols so the preloaded shim calls them instead of libc
test-shim: test-shim.c
	$(CC) $(CFLAGS) $(LDFLAGS) -rdynamic -o $@ $<

.PHONY: test
test: pid2-shim.so test-shim
	./test-shim

.PHONY: install
install: pid2-shim.so
	install -D -m 644 pid2-shim.so $(LIB)/pid2-shim.so
	install -D -m 644 10-pid1.conf $(LIB)/system/init.scope.d/10-pid1.conf
