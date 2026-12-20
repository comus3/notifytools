# notifytools: small desktop-notification helpers, in C (strict rules: strict.mk).
#   claude-notify   Claude Code hooks -> desktop notification
#   bt-notify       Bluetooth device connected / disconnected
#   rice-notify-hold  notifications held while the user is on another session
#   make / make check / make install PREFIX=... / make install-flat DEST=dir   (BUILD=dir for the objects)
HERE := $(dir $(realpath $(lastword $(MAKEFILE_LIST))))
include $(HERE)strict.mk

BUILD ?= $(HERE)build
DEST ?= $(HOME)/.local/lib/notifytools
PREFIX ?= /usr/local
DESTDIR ?=
LIBDIR := $(PREFIX)/lib/notifytools
CFLAGS := $(STRICT_CFLAGS) -I$(HERE)src -I$(HERE)tests $(shell pkg-config --cflags jansson libsystemd)
LIBS := $(shell pkg-config --libs jansson libsystemd)

MODULES := text notify bluez hold session
PROGRAMS := claude-notify bt-notify rice-notify-hold
TESTS := test_text test_bluez test_hold test_session

.PHONY: all check install install-flat clean
all: $(PROGRAMS:%=$(BUILD)/%)

$(BUILD) $(BUILD)/san:
	mkdir -p $@

$(BUILD)/%.o: $(HERE)src/%.c $(wildcard $(HERE)src/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(PROGRAMS:%=$(BUILD)/%): $(BUILD)/%: $(BUILD)/%.o $(MODULES:%=$(BUILD)/%.o)
	$(CC) $(STRICT_LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/san/%.o: $(HERE)src/%.c $(wildcard $(HERE)src/*.h) | $(BUILD)/san
	$(CC) $(CFLAGS) $(SAN_FLAGS) -c $< -o $@
$(BUILD)/san/test_%: $(HERE)tests/test_%.c $(MODULES:%=$(BUILD)/san/%.o)
	$(CC) $(CFLAGS) $(SAN_FLAGS) $^ $(LIBS) -o $@

check: $(TESTS:%=$(BUILD)/san/%)
	@for t in $(TESTS); do nice $(BUILD)/san/$$t || exit 1; done

# System install (packagers): programs in $(PREFIX)/lib/notifytools, links in $(PREFIX)/bin.
#   make install PREFIX=/usr DESTDIR="$$pkgdir"
install: all
	install -D -m 755 -t $(DESTDIR)$(LIBDIR) $(BUILD)/claude-notify $(BUILD)/bt-notify $(BUILD)/rice-notify-hold
	install -d $(DESTDIR)$(PREFIX)/bin
	for p in claude-notify bt-notify rice-notify-hold; do ln -sf ../lib/notifytools/$$p $(DESTDIR)$(PREFIX)/bin/$$p; done
	install -D -m 644 $(HERE)LICENSE $(DESTDIR)$(PREFIX)/share/licenses/notifytools/LICENSE
	install -D -m 644 -t $(DESTDIR)$(PREFIX)/share/doc/notifytools $(HERE)README.md
	cp -r $(HERE)examples $(DESTDIR)$(PREFIX)/share/doc/notifytools/

# Everything in one directory of your choice (a home directory install).
#   make install-flat DEST=~/.local/lib/notifytools
install-flat: all
	install -D -m 755 -t $(DEST) $(BUILD)/claude-notify $(BUILD)/bt-notify $(BUILD)/rice-notify-hold

clean:
	rm -rf $(BUILD)
