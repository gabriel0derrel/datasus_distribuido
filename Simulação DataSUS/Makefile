CC ?= cc
CPPFLAGS ?= -D_POSIX_C_SOURCE=200809L -Iinclude -Iinclude/common -Iinclude/municipio $(shell pkg-config --cflags libtirpc 2>/dev/null)
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
LDFLAGS ?=
LDLIBS ?=
RPC_LIBS := $(shell pkg-config --libs libtirpc 2>/dev/null || echo -ltirpc) -pthread
DEPFLAGS := -MMD -MP

BUILD_DIR := build
OBJ_DIR := $(BUILD_DIR)/obj
COMMON_SRC := common/protocol.c common/network.c common/persistence.c common/domain.c
COMMON_OBJ := $(COMMON_SRC:%.c=$(OBJ_DIR)/%.o)
FED_OBJ := $(OBJ_DIR)/federacao/federacao.o
STATE_OBJ := $(OBJ_DIR)/estado/estado.o $(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/common/rpc_service.o $(OBJ_DIR)/common/datasus_rpc_xdr.o
TEST_MODEL_OBJ := $(OBJ_DIR)/tests/test_model.o
TEST_PROTOCOL_OBJ := $(OBJ_DIR)/tests/test_protocol.o
TEST_MUNI_OBJ := $(OBJ_DIR)/tests/test_municipality_recovery.o
TEST_MUNI_HISTORY_OBJ := $(OBJ_DIR)/tests/test_municipality_history_index.o
TEST_MUNI_CYCLE_OBJ := $(OBJ_DIR)/tests/test_municipality_cycle_reservations.o
TEST_RPC_CRC_OBJ := $(OBJ_DIR)/tests/test_rpc_bad_crc.o
TEST_RPC_IDEMPOTENCY_OBJ := $(OBJ_DIR)/tests/test_rpc_idempotency.o
TEST_RPC_XDR_OBJ := $(OBJ_DIR)/common/datasus_rpc_xdr.o
TEST_RPC_STUB_OBJ := $(OBJ_DIR)/tests/rpc_stubs.o
TEST_DOMAIN_OBJ := $(OBJ_DIR)/tests/test_domain.o
TEST_STATE_TX_OBJ := $(OBJ_DIR)/tests/test_state_transactions.o
TEST_STATE_MIGRATIONS_OBJ := $(OBJ_DIR)/tests/test_state_migrations.o
TEST_FED_MIGRATIONS_OBJ := $(OBJ_DIR)/tests/test_federation_migrations.o
TEST_FED_SEED_OBJ := $(OBJ_DIR)/tests/seed_expired_federation.o
ALL_OBJ := $(COMMON_OBJ) $(FED_OBJ) $(STATE_OBJ) $(TEST_MODEL_OBJ) $(TEST_PROTOCOL_OBJ) $(TEST_MUNI_OBJ) $(TEST_MUNI_HISTORY_OBJ) $(TEST_MUNI_CYCLE_OBJ) $(TEST_RPC_CRC_OBJ) $(TEST_RPC_IDEMPOTENCY_OBJ) $(TEST_RPC_STUB_OBJ) $(TEST_DOMAIN_OBJ) $(TEST_STATE_TX_OBJ) $(TEST_STATE_MIGRATIONS_OBJ) $(TEST_FED_MIGRATIONS_OBJ)
DEPS := $(ALL_OBJ:.o=.d)

.PHONY: all clean test integration integration-federation-socket integration-deadline-recovery integration-temporal integration-temporal-evidence integration-timer-300s integration-completa check check-rpcbind check-test-oracles

all: $(BUILD_DIR)/federacao $(BUILD_DIR)/estado

$(BUILD_DIR)/federacao: $(COMMON_OBJ) $(FED_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/estado: $(COMMON_OBJ) $(STATE_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

# Código XDR gerado pelo rpcgen: mantém a compilação separada das opções
# estritas usadas para os fontes escritos manualmente.
$(OBJ_DIR)/common/datasus_rpc_xdr.o: common/datasus_rpc_xdr.c include/rpc/datasus_rpc.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -std=c11 -O2 -w -c -o $@ $<

$(BUILD_DIR)/test_model: $(TEST_MODEL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/test_protocol: $(COMMON_OBJ) $(TEST_PROTOCOL_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/test_municipality_recovery: $(COMMON_OBJ) $(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/tests/rpc_stubs.o $(TEST_MUNI_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# Testa o índice hash independente da fila no próprio módulo municipal.
$(OBJ_DIR)/tests/test_municipality_history_index.o: tests/test_municipality_history_index.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/test_municipality_history_index: $(COMMON_OBJ) $(TEST_RPC_STUB_OBJ) $(TEST_MUNI_HISTORY_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

# Exercita marcação persistente e resolução real das reservas na virada mensal.
$(OBJ_DIR)/tests/test_municipality_cycle_reservations.o: tests/test_municipality_cycle_reservations.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/test_municipality_cycle_reservations: $(COMMON_OBJ) $(TEST_MUNI_CYCLE_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

$(BUILD_DIR)/test_rpc_bad_crc: $(OBJ_DIR)/common/protocol.o $(TEST_RPC_CRC_OBJ) $(TEST_RPC_XDR_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

$(BUILD_DIR)/test_domain: $(COMMON_OBJ) $(TEST_DOMAIN_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# Inclui o arquivo do Estado para testar funções internas do fluxo transacional.
$(OBJ_DIR)/tests/test_state_transactions.o: tests/test_state_transactions.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/test_state_transactions: $(COMMON_OBJ) $(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/common/rpc_service.o $(TEST_RPC_XDR_OBJ) $(TEST_STATE_TX_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

# Fixtures de compatibilidade para snapshots antigos do Estado e da Federação.
$(OBJ_DIR)/tests/test_state_migrations.o: tests/test_state_migrations.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/test_state_migrations: $(COMMON_OBJ) $(OBJ_DIR)/municipio/municipio.o $(OBJ_DIR)/common/rpc_service.o $(TEST_RPC_XDR_OBJ) $(TEST_STATE_MIGRATIONS_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

$(OBJ_DIR)/tests/test_federation_migrations.o: tests/test_federation_migrations.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/test_federation_migrations: $(COMMON_OBJ) $(TEST_FED_MIGRATIONS_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# Fixture de diário vencido para a regressão de reconexão da Federação.
$(OBJ_DIR)/tests/seed_expired_federation.o: tests/seed_expired_federation.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wno-unused-function $(DEPFLAGS) -c -o $@ $<

$(BUILD_DIR)/seed_expired_federation: $(COMMON_OBJ) $(TEST_FED_SEED_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/test_rpc_idempotency: $(COMMON_OBJ) $(TEST_RPC_IDEMPOTENCY_OBJ) $(TEST_RPC_XDR_OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(RPC_LIBS)

$(OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(DEPFLAGS) -c -o $@ $<

test: $(BUILD_DIR)/test_model $(BUILD_DIR)/test_protocol $(BUILD_DIR)/test_municipality_recovery $(BUILD_DIR)/test_municipality_history_index $(BUILD_DIR)/test_municipality_cycle_reservations $(BUILD_DIR)/test_domain $(BUILD_DIR)/test_state_transactions $(BUILD_DIR)/test_state_migrations $(BUILD_DIR)/test_federation_migrations
	$(BUILD_DIR)/test_model
	$(BUILD_DIR)/test_protocol
	$(BUILD_DIR)/test_municipality_recovery
	$(BUILD_DIR)/test_municipality_history_index
	$(BUILD_DIR)/test_municipality_cycle_reservations
	$(BUILD_DIR)/test_domain
	$(BUILD_DIR)/test_state_transactions
	$(BUILD_DIR)/test_state_migrations
	$(BUILD_DIR)/test_federation_migrations

check-rpcbind:
	sh tests/check_rpcbind.sh

check-test-oracles:
	python3 tests/check_integration_oracles.py
	python3 tests/check_csv_fixtures.py
	sh tests/test_helpers_unit.sh

integration-federation-socket: all $(BUILD_DIR)/seed_expired_federation
	python3 tests/integration_federation_protocol.py
	python3 tests/integration_federation_deadline_recovery.py

integration-deadline-recovery: all $(BUILD_DIR)/seed_expired_federation
	python3 tests/integration_federation_deadline_recovery.py

integration: all $(BUILD_DIR)/test_rpc_bad_crc $(BUILD_DIR)/test_rpc_idempotency $(BUILD_DIR)/seed_expired_federation check-rpcbind check-test-oracles
	python3 tests/integration_federation_protocol.py
	python3 tests/integration_federation_deadline_recovery.py
	sh tests/integration_own_municipality.sh
	sh tests/integration_local.sh
	sh tests/integration_unregistered_origin.sh
	sh tests/integration_state_recovery.sh
	sh tests/integration_debt_limit.sh
	sh tests/integration_debt_recovery.sh
	sh tests/integration_repass_before_first_allocation.sh
	sh tests/integration_repass_after_five.sh
	sh tests/integration_repass_lost_municipal_ack.sh
	sh tests/integration_federation_final_ack_recovery.sh
	sh tests/integration_csv_live_append.sh

integration-temporal: all $(BUILD_DIR)/test_rpc_bad_crc $(BUILD_DIR)/test_rpc_idempotency check-rpcbind check-test-oracles
	sh tests/integration_state_240s_recovery.sh

integration-temporal-evidence:
	@test -n "$(EVIDENCE_DIR)" || { echo "Uso: make integration-temporal-evidence EVIDENCE_DIR=/caminho/evidencias" >&2; exit 2; }
	python3 tests/validar_evidencia_temporal_240s.py "$(EVIDENCE_DIR)"

integration-timer-300s: all $(BUILD_DIR)/test_rpc_bad_crc $(BUILD_DIR)/test_rpc_idempotency check-rpcbind
	sh tests/integration_timer_300s.sh

# Executa sequencialmente a suíte rápida e os dois ensaios de tempo real.
integration-completa:
	$(MAKE) test
	$(MAKE) integration
	$(MAKE) integration-temporal
	$(MAKE) integration-timer-300s

check: test integration

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
