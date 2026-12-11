#ifndef DATASUS_DOMAIN_H
#define DATASUS_DOMAIN_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"

#define DATASUS_TRANSACTION_SEQUENCE_BITS 19u
#define DATASUS_TRANSACTION_SEQUENCE_MAX ((UINT32_C(1) << DATASUS_TRANSACTION_SEQUENCE_BITS) - 1u)
#define DATASUS_MAX_TRANSACTION_HISTORY 1000000u

enum datasus_transaction_status {
    DATASUS_TX_PENDING = 1,
    DATASUS_TX_PROCESSED = 2,
    DATASUS_TX_REJECTED = 3
};

struct datasus_municipal_debt {
    uint8_t debtor_state;
    uint8_t reserved;
    uint16_t debtor_municipality_global;
    uint32_t quantity[SERVICE_COUNT];
};

struct datasus_municipal_debt_stack {
    struct datasus_municipal_debt *items;
    size_t size;
    size_t capacity;
};

struct datasus_municipality_stock {
    int64_t available[SERVICE_COUNT];
    int64_t reserved[SERVICE_COUNT];
};

struct datasus_transaction {
    uint32_t transaction_id;
    uint16_t municipality_global;
    uint8_t service;
    uint8_t status;
    uint64_t user_id;
    uint32_t result_code;
    uint64_t arrival_sequence;
};

struct datasus_transaction_queue {
    struct datasus_transaction *items;
    size_t size;
    size_t capacity;
    size_t head;
};

/* ID global de transação: [13 bits de Município | 19 bits de sequência]. */
int datasus_transaction_id_make(uint16_t municipality_global,
                                uint32_t sequence,
                                uint32_t *transaction_id);
uint16_t datasus_transaction_id_municipality(uint32_t transaction_id);
uint32_t datasus_transaction_id_sequence(uint32_t transaction_id);

/* Coleção variável de dívidas municipais, agrupável pelo par Estado/Município. */
void datasus_debt_stack_init(struct datasus_municipal_debt_stack *stack);
void datasus_debt_stack_destroy(struct datasus_municipal_debt_stack *stack);
int datasus_debt_stack_add(struct datasus_municipal_debt_stack *stack,
                           uint8_t debtor_state,
                           uint16_t debtor_municipality_global,
                           enum servico service,
                           uint32_t quantity);
int datasus_debt_stack_subtract(struct datasus_municipal_debt_stack *stack,
                                uint8_t debtor_state,
                                uint16_t debtor_municipality_global,
                                enum servico service,
                                uint32_t quantity);
int datasus_debt_stack_clone(struct datasus_municipal_debt_stack *destination,
                             const struct datasus_municipal_debt_stack *source);

/* Reserva sem consumir; commit consome disponível e reserva. Uma rejeição
 * libera apenas a reserva atual; se ela atravessou uma virada mensal, descarta
 * também a unidade antiga que foi mantida fora da nova cota livre. */
int datasus_municipality_reserve(struct datasus_municipality_stock *stock,
                                 enum servico service);
int datasus_municipality_commit(struct datasus_municipality_stock *stock,
                                enum servico service);
int datasus_municipality_reject(struct datasus_municipality_stock *stock,
                                enum servico service,
                                int reservation_crossed_cycle);
int datasus_municipality_apply_allocation(
    struct datasus_municipality_stock *stock,
    const int64_t available[SERVICE_COUNT]);

/* Fila FIFO persistível por quem chama; o módulo conserva a ordem de chegada. */
void datasus_transaction_queue_init(struct datasus_transaction_queue *queue);
void datasus_transaction_queue_destroy(struct datasus_transaction_queue *queue);
int datasus_transaction_queue_push(struct datasus_transaction_queue *queue,
                                   const struct datasus_transaction *transaction);
int datasus_transaction_queue_pop(struct datasus_transaction_queue *queue,
                                  struct datasus_transaction *transaction);

#endif
