CC := gcc
CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -O2 -D_DEFAULT_SOURCE
LDFLAGS :=

PROJECT := laba4
SRC_DIR := src
BIN_DIR := bin

TARGETS := $(BIN_DIR)/server $(BIN_DIR)/client $(BIN_DIR)/test_client

.PHONY: all clean

all: $(TARGETS)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(BIN_DIR)/server: $(SRC_DIR)/server.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

$(BIN_DIR)/client: $(SRC_DIR)/client.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

$(BIN_DIR)/test_client: $(SRC_DIR)/test_client.c | $(BIN_DIR)
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS)

clean:
	rm -rf $(BIN_DIR)
