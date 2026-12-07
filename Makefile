CC ?= cc
CPPFLAGS ?= -D_POSIX_C_SOURCE=200809L -Icommon -Imunicipio
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?=

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
COMMON_SRC := common/protocol.c common/network.c common/persistence.c
COMMON_OBJ := $(COMMON_SRC:%.c=$(OBJ_DIR)/%.o)

.PHONY: all clean test

all: $(BUILD_DIR)/federacao $(BUILD_DIR)/estado

$(BUILD_DIR)/federacao: $(COMMON_OBJ) $(OBJ_DIR)/federacao/federacao.o
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/estado: $(COMMON_OBJ) $(OBJ_DIR)/estado/estado.o $(OBJ_DIR)/municipio/municipio.o
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/test_model: $(OBJ_DIR)/testes/test_model.o
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/test_protocol: $(COMMON_OBJ) $(OBJ_DIR)/testes/test_protocol.o
	$(CC) $(LDFLAGS) -o $@ $^

test: $(BUILD_DIR)/test_model $(BUILD_DIR)/test_protocol
	$(BUILD_DIR)/test_model
	$(BUILD_DIR)/test_protocol

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
