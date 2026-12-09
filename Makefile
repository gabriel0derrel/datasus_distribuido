CC ?= cc
CPPFLAGS ?= -D_POSIX_C_SOURCE=200809L -Icommon -Imunicipio
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
RPC_CFLAGS ?= $(shell pkg-config --cflags libtirpc)
RPC_LIBS ?= $(shell pkg-config --libs libtirpc)
LDFLAGS ?=

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
COMMON_SRC := common/protocol.c common/network.c common/persistence.c
COMMON_OBJ := $(COMMON_SRC:%.c=$(OBJ_DIR)/%.o)

.PHONY: all clean

all: $(BUILD_DIR)/federacao $(BUILD_DIR)/estado

$(BUILD_DIR)/federacao: $(COMMON_OBJ) $(OBJ_DIR)/federacao/federacao.o
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/estado: $(COMMON_OBJ) $(OBJ_DIR)/estado/estado.o $(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/common/rpc.o
	$(CC) $(LDFLAGS) -o $@ $^ $(RPC_LIBS) -pthread

$(OBJ_DIR)/common/rpc.o: CPPFLAGS += $(RPC_CFLAGS)

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread -c -o $@ $<

clean:
	rm -rf $(BUILD_DIR)
