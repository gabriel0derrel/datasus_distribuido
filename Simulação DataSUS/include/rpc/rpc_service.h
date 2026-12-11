#ifndef DATASUS_RPC_SERVICE_H
#define DATASUS_RPC_SERVICE_H

#include <stdint.h>

enum datasus_rpc_transaction_status {
    DATASUS_RPC_UNKNOWN = 0,
    DATASUS_RPC_PENDING = 1,
    DATASUS_RPC_PROCESSED = 2,
    DATASUS_RPC_REJECTED = 3
};

typedef int (*rpc_allocation_callback)(uint64_t cycle_id,
                                      uint16_t municipality_id,
                                      uint32_t consultations,
                                      uint32_t vaccines,
                                      uint32_t pending_consultations,
                                      uint32_t pending_vaccines);
typedef int (*rpc_shutdown_callback)(void);

int rpc_service_start(uint8_t state_id);
void rpc_service_stop(uint8_t state_id);
/* Envia (ou retransmite idempotentemente) uma transação. Retorna status 0..3. */
int rpc_register_operation(uint8_t state_id, const char *host,
                           uint32_t operation_id, uint64_t user_id,
                           uint16_t serving_municipality,
                           uint8_t service_type);
/* Consulta separada do estado definitivo/persistido da transação. */
int rpc_query_operation(uint8_t state_id, const char *host,
                        uint32_t operation_id,
                        uint16_t serving_municipality);

int rpc_municipality_service_start(uint16_t municipality_id,
                                   rpc_allocation_callback allocation_callback,
                                   rpc_shutdown_callback shutdown_callback);
void rpc_municipality_service_stop(uint16_t municipality_id);
int rpc_set_municipality_allocation(uint64_t cycle_id,
                                    uint16_t municipality_id,
                                    const char *host,
                                    uint32_t consultations,
                                    uint32_t vaccines,
                                    uint32_t pending_consultations,
                                    uint32_t pending_vaccines);
int rpc_municipality_is_alive(uint16_t municipality_id, const char *host);
int rpc_municipality_shutdown(uint16_t municipality_id, const char *host);

#endif
