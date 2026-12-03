# GW-SVK host tests: pure protocol helpers built with the host gcc (HOST_TEST) and sanitizers.
#
#   make -C SirenVoiceKeypad/firmware/test_host

CC      ?= gcc
CFLAGS  := -std=c99 -Wall -Wextra -Werror -g -DHOST_TEST -I../src
SANITIZE ?= -fsanitize=address,undefined -fno-omit-frame-pointer
BUILD   := build

TESTS := $(BUILD)/test_msp430 $(BUILD)/test_nfc

.PHONY: all clean
all: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

$(BUILD):
	mkdir -p $@

$(BUILD)/test_msp430: test_msp430.c ../src/msp430_keypad.c | $(BUILD)
	$(CC) $(CFLAGS) $(SANITIZE) $^ -o $@

$(BUILD)/test_nfc: test_nfc.c ../src/nfc.c | $(BUILD)
	$(CC) $(CFLAGS) $(SANITIZE) $^ -o $@

clean:
	rm -rf $(BUILD)
