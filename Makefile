# notifytools: small desktop-notification helpers, in C (strict rules: strict.mk).
#   claude-notify   Claude Code hooks -> desktop notification
#   bt-notify       Bluetooth device connected / disconnected
#   rice-notify-hold  notifications held while the user is on another session
#   make / make check / make install DEST=~/.local/state/notifytools   (BUILD=dir for the objects)
HERE := $(dir $(realpath $(lastword $(MAKEFILE_LIST))))
include $(HERE)strict.mk

BUILD ?= $(HERE)build
DEST ?= $(HOME)/.local/state/notifytools
CFLAGS := $(STRICT_CFLAGS) -I$(HERE)src -I$(HERE)tests $(shell pkg-config --cflags jansson libsystemd)
LIBS := $(shell pkg-config --libs jansson libsystemd)

MODULES := text notify bluez hold
PROGRAMS := claude-notify bt-notify rice-notify-hold
TESTS := test_text test_bluez test_hold

.PHONY: all check install clean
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

install: all
	install -D -m 755 -t $(DEST) $(PROGRAMS:%=$(BUILD)/%)

clean:
	rm -rf $(BUILD)
