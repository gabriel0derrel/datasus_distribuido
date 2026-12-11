#include "rpc/rpc_service.h"

/* Dublês restritos ao teste de recuperação offline: o objetivo é manter o
 * Município sem um Estado RPC alcançável e observar sua fila persistente. */
int rpc_municipality_service_start(uint16_t municipality_id,
                                   rpc_allocation_callback allocation_callback,
                                   rpc_shutdown_callback shutdown_callback)
{
    (void)municipality_id;
    (void)allocation_callback;
    (void)shutdown_callback;
    return 0;
}

void rpc_municipality_service_stop(uint16_t municipality_id)
{
    (void)municipality_id;
}

int rpc_register_operation(uint8_t state_id, const char *host,
                           uint32_t operation_id, uint64_t user_id,
                           uint16_t serving_municipality,
                           uint8_t service_type)
{
    (void)state_id;
    (void)host;
    (void)operation_id;
    (void)user_id;
    (void)serving_municipality;
    (void)service_type;
    return -1;
}

int rpc_query_operation(uint8_t state_id, const char *host,
                        uint32_t operation_id,
                        uint16_t serving_municipality)
{
    (void)state_id;
    (void)host;
    (void)operation_id;
    (void)serving_municipality;
    return -1;
}
