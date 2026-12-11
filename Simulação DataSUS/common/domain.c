#include "domain.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>


int datasus_transaction_id_make(uint16_t municipality_global,
                                uint32_t sequence,
                                uint32_t *transaction_id)
{
    if (transaction_id == NULL || municipality_global > MAX_GLOBAL_MUNICIPALITY_ID ||
        sequence == 0u || sequence > DATASUS_TRANSACTION_SEQUENCE_MAX) {
        errno = EINVAL;
        return -1;
    }
    *transaction_id = ((uint32_t)municipality_global <<
                       DATASUS_TRANSACTION_SEQUENCE_BITS) | sequence;
    return 0;
}

uint16_t datasus_transaction_id_municipality(uint32_t transaction_id)
{
    return (uint16_t)(transaction_id >> DATASUS_TRANSACTION_SEQUENCE_BITS);
}

uint32_t datasus_transaction_id_sequence(uint32_t transaction_id)
{
    return transaction_id & DATASUS_TRANSACTION_SEQUENCE_MAX;
}

void datasus_debt_stack_init(struct datasus_municipal_debt_stack *stack)
{
    if (stack != NULL)
        memset(stack, 0, sizeof(*stack));
}

void datasus_debt_stack_destroy(struct datasus_municipal_debt_stack *stack)
{
    if (stack == NULL)
        return;
    free(stack->items);
    memset(stack, 0, sizeof(*stack));
}

static int debt_stack_reserve(struct datasus_municipal_debt_stack *stack,
                              size_t wanted)
{
    size_t capacity;
    struct datasus_municipal_debt *items;
    if (wanted <= stack->capacity)
        return 0;
    capacity = stack->capacity == 0u ? 8u : stack->capacity;
    while (capacity < wanted) {
        if (capacity > SIZE_MAX / 2u) {
            errno = EOVERFLOW;
            return -1;
        }
        capacity *= 2u;
    }
    if (capacity > SIZE_MAX / sizeof(*items)) {
        errno = EOVERFLOW;
        return -1;
    }
    items = realloc(stack->items, capacity * sizeof(*items));
    if (items == NULL)
        return -1;
    stack->items = items;
    stack->capacity = capacity;
    return 0;
}

int datasus_debt_stack_add(struct datasus_municipal_debt_stack *stack,
                           uint8_t debtor_state,
                           uint16_t debtor_municipality_global,
                           enum servico service,
                           uint32_t quantity)
{
    size_t i;
    uint64_t sum;
    if (stack == NULL || debtor_state >= MAX_STATES ||
        !datasus_municipality_global_id_valid(debtor_municipality_global) ||
        !datasus_municipality_local_index(debtor_state, debtor_municipality_global, NULL) ||
        (unsigned int)service >= SERVICE_COUNT || quantity == 0u) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0; i < stack->size; ++i) {
        struct datasus_municipal_debt *entry = &stack->items[i];
        if (entry->debtor_state == debtor_state &&
            entry->debtor_municipality_global == debtor_municipality_global) {
            sum = (uint64_t)entry->quantity[(unsigned int)service] + quantity;
            if (sum > UINT32_MAX) {
                errno = ERANGE;
                return -1;
            }
            entry->quantity[(unsigned int)service] = (uint32_t)sum;
            return 0;
        }
    }
    if (debt_stack_reserve(stack, stack->size + 1u) < 0)
        return -1;
    {
        struct datasus_municipal_debt *entry = &stack->items[stack->size++];
        memset(entry, 0, sizeof(*entry));
        entry->debtor_state = debtor_state;
        entry->debtor_municipality_global = debtor_municipality_global;
        entry->quantity[(unsigned int)service] = quantity;
    }
    return 0;
}

int datasus_debt_stack_subtract(struct datasus_municipal_debt_stack *stack,
                                uint8_t debtor_state,
                                uint16_t debtor_municipality_global,
                                enum servico service,
                                uint32_t quantity)
{
    size_t i;
    if (stack == NULL || debtor_state >= MAX_STATES ||
        !datasus_municipality_global_id_valid(debtor_municipality_global) ||
        !datasus_municipality_local_index(debtor_state, debtor_municipality_global, NULL) ||
        (unsigned int)service >= SERVICE_COUNT || quantity == 0u) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0u; i < stack->size; ++i) {
        struct datasus_municipal_debt *entry = &stack->items[i];
        if (entry->debtor_state == debtor_state &&
            entry->debtor_municipality_global == debtor_municipality_global) {
            unsigned int slot = (unsigned int)service;
            if (entry->quantity[slot] < quantity) {
                errno = ERANGE;
                return -1;
            }
            entry->quantity[slot] -= quantity;
            if (entry->quantity[CONSULTA] == 0u &&
                entry->quantity[VACINA] == 0u) {
                memmove(entry, entry + 1u,
                        (stack->size - i - 1u) * sizeof(*entry));
                --stack->size;
            }
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}

int datasus_debt_stack_clone(struct datasus_municipal_debt_stack *destination,
                             const struct datasus_municipal_debt_stack *source)
{
    if (destination == NULL || source == NULL) {
        errno = EINVAL;
        return -1;
    }
    datasus_debt_stack_init(destination);
    if (source->size == 0u)
        return 0;
    if (source->size > SIZE_MAX / sizeof(*source->items)) {
        errno = EOVERFLOW;
        return -1;
    }
    destination->items = malloc(source->size * sizeof(*source->items));
    if (destination->items == NULL)
        return -1;
    memcpy(destination->items, source->items,
           source->size * sizeof(*source->items));
    destination->size = source->size;
    destination->capacity = source->size;
    return 0;
}

int datasus_municipality_reserve(struct datasus_municipality_stock *stock,
                                 enum servico service)
{
    unsigned int s = (unsigned int)service;
    if (stock == NULL || s >= SERVICE_COUNT ||
        stock->available[s] < 0 || stock->reserved[s] < 0 ||
        stock->reserved[s] > stock->available[s]) {
        errno = EINVAL;
        return -1;
    }
    if (stock->reserved[s] == stock->available[s]) {
        errno = ENOSPC;
        return 0;
    }
    if (stock->reserved[s] == INT64_MAX) {
        errno = ERANGE;
        return -1;
    }
    ++stock->reserved[s];
    return 1;
}

int datasus_municipality_commit(struct datasus_municipality_stock *stock,
                                enum servico service)
{
    unsigned int s = (unsigned int)service;
    if (stock == NULL || s >= SERVICE_COUNT || stock->reserved[s] <= 0 ||
        stock->available[s] <= 0 ||
        stock->reserved[s] > stock->available[s]) {
        errno = EINVAL;
        return -1;
    }
    /* Uma confirmação definitiva sempre consome a unidade reservada. */
    --stock->available[s];
    --stock->reserved[s];
    return 0;
}

int datasus_municipality_reject(struct datasus_municipality_stock *stock,
                                enum servico service,
                                int reservation_crossed_cycle)
{
    unsigned int s = (unsigned int)service;
    if (stock == NULL || s >= SERVICE_COUNT ||
        (reservation_crossed_cycle != 0 && reservation_crossed_cycle != 1) ||
        stock->available[s] < 0 || stock->reserved[s] <= 0 ||
        stock->reserved[s] > stock->available[s] ||
        (reservation_crossed_cycle != 0 && stock->available[s] == 0)) {
        errno = EINVAL;
        return -1;
    }
    --stock->reserved[s];
    if (reservation_crossed_cycle != 0)
        --stock->available[s]; /* descarta unidade reservada da competência anterior */
    return 0;
}

int datasus_municipality_apply_allocation(
    struct datasus_municipality_stock *stock,
    const int64_t available[SERVICE_COUNT])
{
    unsigned int service;

    if (stock == NULL || available == NULL) {
        errno = EINVAL;
        return -1;
    }
    for (service = 0u; service < SERVICE_COUNT; ++service) {
        if (available[service] < 0 || stock->reserved[service] < 0 ||
            available[service] > INT64_MAX - stock->reserved[service]) {
            errno = available[service] < 0 || stock->reserved[service] < 0
                ? EINVAL : ERANGE;
            return -1;
        }
    }
    /* O valor recebido é o saldo livre da nova competência. Reservas de
     * transações ainda pendentes permanecem no total não consumido. Assim,
     * (disponível - reservado) continua exatamente igual à nova cota livre,
     * e uma confirmação posterior sempre consome uma unidade existente. */
    for (service = 0u; service < SERVICE_COUNT; ++service)
        stock->available[service] = available[service] + stock->reserved[service];
    return 0;
}

void datasus_transaction_queue_init(struct datasus_transaction_queue *queue)
{
    if (queue != NULL)
        memset(queue, 0, sizeof(*queue));
}

void datasus_transaction_queue_destroy(struct datasus_transaction_queue *queue)
{
    if (queue == NULL)
        return;
    free(queue->items);
    memset(queue, 0, sizeof(*queue));
}

int datasus_transaction_queue_push(struct datasus_transaction_queue *queue,
                                   const struct datasus_transaction *transaction)
{
    struct datasus_transaction *items;
    size_t capacity;
    if (queue == NULL || transaction == NULL ||
        transaction->transaction_id == 0u ||
        !datasus_municipality_global_id_valid(transaction->municipality_global) ||
        transaction->service >= SERVICE_COUNT ||
        transaction->status != DATASUS_TX_PENDING) {
        errno = EINVAL;
        return -1;
    }
    if (queue->size == queue->capacity) {
        capacity = queue->capacity == 0u ? 8u : queue->capacity * 2u;
        if (capacity < queue->capacity ||
            capacity > SIZE_MAX / sizeof(*items)) {
            errno = EOVERFLOW;
            return -1;
        }
        items = realloc(queue->items, capacity * sizeof(*items));
        if (items == NULL)
            return -1;
        queue->items = items;
        queue->capacity = capacity;
    }
    queue->items[queue->size++] = *transaction;
    return 0;
}

int datasus_transaction_queue_pop(struct datasus_transaction_queue *queue,
                                  struct datasus_transaction *transaction)
{
    if (queue == NULL || transaction == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (queue->head == queue->size)
        return 0;
    *transaction = queue->items[queue->head++];
    if (queue->head == queue->size) {
        queue->head = 0u;
        queue->size = 0u;
    }
    return 1;
}
