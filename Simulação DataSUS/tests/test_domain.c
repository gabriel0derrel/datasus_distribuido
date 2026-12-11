#include "domain.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void test_transaction_id(void)
{
    uint32_t id;
    assert(datasus_transaction_id_make(301u, 1u, &id) == 0);
    assert(datasus_transaction_id_municipality(id) == 301u);
    assert(datasus_transaction_id_sequence(id) == 1u);
    assert(datasus_transaction_id_make(8191u,
        DATASUS_TRANSACTION_SEQUENCE_MAX, &id) == 0);
    assert(id == UINT32_MAX);
    assert(datasus_transaction_id_municipality(id) == 8191u);
    assert(datasus_transaction_id_sequence(id) ==
           DATASUS_TRANSACTION_SEQUENCE_MAX);
    assert(datasus_transaction_id_make(8192u, 1u, &id) == -1);
    assert(datasus_transaction_id_make(1u, 0u, &id) == -1);
}

static void test_dynamic_debt_stack(void)
{
    struct datasus_municipal_debt_stack stack;
    datasus_debt_stack_init(&stack);
    assert(datasus_debt_stack_add(&stack, 1u, 10u, CONSULTA, 255u) == 0);
    assert(datasus_debt_stack_add(&stack, 1u, 10u, CONSULTA, 45u) == 0);
    assert(datasus_debt_stack_add(&stack, 1u, 11u, VACINA, 270u) == 0);
    assert(stack.size == 2u);
    assert(stack.items[0].debtor_state == 1u);
    assert(stack.items[0].debtor_municipality_global == 10u);
    assert(stack.items[0].quantity[CONSULTA] == 300u);
    assert(stack.items[1].quantity[VACINA] == 270u);
    datasus_debt_stack_destroy(&stack);
}

static void test_reservations_and_fifo(void)
{
    struct datasus_municipality_stock stock = {{50u, 50u}, {0u, 0u}};
    struct datasus_municipality_stock rejeicao = {{50u, 50u}, {0u, 0u}};
    struct datasus_municipality_stock rejeicao_corrente = {{50u, 50u}, {0u, 0u}};
    int64_t new_stock[SERVICE_COUNT] = {0u, 42u};
    struct datasus_transaction_queue queue;
    struct datasus_transaction a = {1u, 1u, CONSULTA,
        DATASUS_TX_PENDING, 10u, 0u, 1u};
    struct datasus_transaction b = {2u, 2u, VACINA,
        DATASUS_TX_PENDING, 11u, 0u, 2u};
    struct datasus_transaction out;

    /* Uma reserva que atravessa a virada mensal precisa continuar dentro do
     * estoque total, mesmo quando a nova cota livre é zero. */
    assert(datasus_municipality_reserve(&stock, CONSULTA) == 1);
    assert(datasus_municipality_reserve(&stock, CONSULTA) == 1);
    assert(stock.available[CONSULTA] == 50u && stock.reserved[CONSULTA] == 2u);
    assert(datasus_municipality_apply_allocation(&stock, new_stock) == 0);
    assert(stock.available[CONSULTA] == 2u && stock.reserved[CONSULTA] == 2u);
    assert(stock.available[CONSULTA] - stock.reserved[CONSULTA] == 0u);
    assert(datasus_municipality_reserve(&stock, CONSULTA) == 0);
    assert(datasus_municipality_commit(&stock, CONSULTA) == 0);
    assert(stock.available[CONSULTA] == 1u && stock.reserved[CONSULTA] == 1u);
    assert(datasus_municipality_commit(&stock, CONSULTA) == 0);
    assert(stock.available[CONSULTA] == 0u && stock.reserved[CONSULTA] == 0u);

    /* Se a operação antiga for rejeitada, somente a reserva é liberada. */
    assert(datasus_municipality_reserve(&rejeicao, CONSULTA) == 1);
    assert(datasus_municipality_apply_allocation(&rejeicao, new_stock) == 0);
    assert(rejeicao.available[CONSULTA] == 1u &&
           rejeicao.reserved[CONSULTA] == 1u);
    assert(datasus_municipality_reject(&rejeicao, CONSULTA, 1) == 0);
    assert(rejeicao.reserved[CONSULTA] == 0u &&
           rejeicao.available[CONSULTA] == 0u);
    assert(datasus_municipality_reserve(&rejeicao, CONSULTA) == 0);

    /* Rejeição de uma solicitação criada após a alocação libera a reserva,
     * preservando a cota do mesmo ciclo. */
    assert(datasus_municipality_reserve(&rejeicao_corrente, VACINA) == 1);
    assert(datasus_municipality_reject(&rejeicao_corrente, VACINA, 0) == 0);
    assert(rejeicao_corrente.reserved[VACINA] == 0u &&
           rejeicao_corrente.available[VACINA] == 50u);
    assert(datasus_municipality_reserve(&rejeicao_corrente, VACINA) == 1);
    assert(datasus_municipality_commit(&rejeicao_corrente, VACINA) == 0);
    assert(rejeicao_corrente.available[VACINA] == 49u &&
           rejeicao_corrente.reserved[VACINA] == 0u);

    assert(datasus_municipality_reserve(&stock, VACINA) == 1);
    assert(datasus_municipality_commit(&stock, VACINA) == 0);
    assert(stock.available[VACINA] == 41u && stock.reserved[VACINA] == 0u);

    datasus_transaction_queue_init(&queue);
    assert(datasus_transaction_queue_push(&queue, &a) == 0);
    assert(datasus_transaction_queue_push(&queue, &b) == 0);
    assert(datasus_transaction_queue_pop(&queue, &out) == 1);
    assert(out.transaction_id == 1u);
    assert(datasus_transaction_queue_pop(&queue, &out) == 1);
    assert(out.transaction_id == 2u);
    assert(datasus_transaction_queue_pop(&queue, &out) == 0);
    datasus_transaction_queue_destroy(&queue);
}

int main(void)
{
    test_transaction_id();
    test_dynamic_debt_stack();
    test_reservations_and_fifo();
    puts("test_domain: OK (IDs 13/19, pilhas dinâmicas, dívidas >255, reservas na virada mensal, rejeição de reservas herdadas e FIFO)");
    return 0;
}
