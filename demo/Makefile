ROOT := ..
SHELL := /bin/bash
CC ?= cc
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -I$(ROOT)/comum -I$(ROOT)/municipio
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
RPC_CFLAGS ?= $(shell pkg-config --cflags libtirpc)
RPC_LIBS ?= $(shell pkg-config --libs libtirpc)
LDFLAGS ?=

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
FONTES_COMUNS := comum/mensagens_binarias.c comum/socket.c comum/persistencia_arquivos.c comum/variaveis_gerais.c
OBJETOS_COMUNS := $(FONTES_COMUNS:%.c=$(OBJ_DIR)/%.o)

.PHONY: all federacao estado-0 estado-1 logs reset clean

all: $(BUILD_DIR)/federacao $(BUILD_DIR)/estado

$(BUILD_DIR)/federacao: $(OBJETOS_COMUNS) $(OBJ_DIR)/federacao/federacao.o
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/estado: $(OBJETOS_COMUNS) $(OBJ_DIR)/estado/estado.o \
		$(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/comum/rpc.o
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -pthread -o $@ $^ $(RPC_LIBS)

$(OBJ_DIR)/comum/rpc.o: CPPFLAGS += $(RPC_CFLAGS) -pthread

$(OBJ_DIR)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

federacao: $(BUILD_DIR)/federacao
	@mkdir -p logs data/federacao
	@echo "Logs: demo/logs/federacao.log"
	@set -o pipefail; stdbuf -oL -eL ./$(BUILD_DIR)/federacao \
		--data-dir data/federacao 2>&1 | tee -a logs/federacao.log

estado-0: $(BUILD_DIR)/estado
	@mkdir -p logs data/municipios data/estado_0
	@echo "Logs: demo/logs/estado-0.log (inclui os municípios 0 a 9)"
	@set -o pipefail; stdbuf -oL -eL ./$(BUILD_DIR)/estado \
		--id 0 --federacao 127.0.0.1:1701 --data-dir data \
		--csv-dir ../usuarios 2>&1 | tee -a logs/estado-0.log

estado-1: $(BUILD_DIR)/estado
	@mkdir -p logs data/municipios data/estado_1
	@echo "Logs: demo/logs/estado-1.log (inclui os municípios 10 a 19)"
	@set -o pipefail; stdbuf -oL -eL ./$(BUILD_DIR)/estado \
		--id 1 --federacao 127.0.0.1:1701 --data-dir data \
		--csv-dir ../usuarios 2>&1 | tee -a logs/estado-1.log

logs:
	@mkdir -p logs
	@touch logs/federacao.log logs/estado-0.log logs/estado-1.log
	tail -n +1 -F logs/federacao.log logs/estado-0.log logs/estado-1.log

reset:
	rm -rf -- data logs

clean:
	rm -rf -- $(BUILD_DIR)
