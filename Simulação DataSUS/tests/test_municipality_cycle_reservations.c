#define _POSIX_C_SOURCE 200809L
/* Testa a implementação real do Município, incluindo marcação persistente de
 * reservas que atravessam o repasse e sua resolução assíncrona. */
#define main datasus_municipio_programa_main
#include "../municipio/municipio.c"
#undef main

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TEST_MUNICIPIO_GLOBAL 300u
#define TEST_ESTADO 30u

static int rpc_status_teste = DATASUS_RPC_PENDING;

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
    return rpc_status_teste;
}

int rpc_query_operation(uint8_t state_id, const char *host,
                        uint32_t operation_id,
                        uint16_t serving_municipality)
{
    (void)state_id;
    (void)host;
    (void)operation_id;
    (void)serving_municipality;
    return rpc_status_teste;
}

int rpc_set_municipality_allocation(uint64_t cycle_id,
                                    uint16_t municipality_id,
                                    const char *host,
                                    uint32_t consultations,
                                    uint32_t vaccines,
                                    uint32_t pending_consultations,
                                    uint32_t pending_vaccines)
{
    (void)cycle_id;
    (void)municipality_id;
    (void)host;
    (void)consultations;
    (void)vaccines;
    (void)pending_consultations;
    (void)pending_vaccines;
    return 1;
}

int rpc_municipality_is_alive(uint16_t municipality_id, const char *host)
{
    (void)municipality_id;
    (void)host;
    return 1;
}

int rpc_municipality_shutdown(uint16_t municipality_id, const char *host)
{
    (void)municipality_id;
    (void)host;
    return 1;
}

static void preparar_estado_com_pendente(struct estado_municipal *estado,
                                          uint32_t sequencia,
                                          const char *caminho)
{
    memset(estado, 0, sizeof(*estado));
    estado->estoque.marca = MARCA_ESTOQUE;
    estado->estoque.versao = VERSAO_ESTOQUE;
    estado->estoque.estoque_disponivel[CONSULTA] = 50;
    estado->estoque.estoque_disponivel[VACINA] = 50;
    estado->estoque.estoque_reservado[CONSULTA] = 1;
    estado->estoque.quantidade_pendentes = 1u;
    estado->estoque.proxima_sequencia = (uint64_t)sequencia + 1u;
    estado->estoque.proximo_id_registro = 2u;
    estado->estoque.quantidade_registros = 1u;
    estado->registros = calloc(1u, sizeof(*estado->registros));
    estado->pendentes = calloc(1u, sizeof(*estado->pendentes));
    assert(estado->registros != NULL && estado->pendentes != NULL);
    assert(datasus_transaction_id_make(TEST_MUNICIPIO_GLOBAL, sequencia,
                                       &estado->pendentes[0].id_operacao) == 0);
    estado->pendentes[0].id_usuario = make_user_id(555u, TEST_ESTADO,
                                                    TEST_MUNICIPIO_GLOBAL);
    estado->pendentes[0].municipio_atendimento = TEST_MUNICIPIO_GLOBAL;
    estado->pendentes[0].servico = CONSULTA;
    estado->registros[0].id_registro = 1u;
    estado->registros[0].id_operacao = estado->pendentes[0].id_operacao;
    estado->registros[0].id_usuario = estado->pendentes[0].id_usuario;
    estado->registros[0].instante_unix = (int64_t)time(NULL);
    estado->registros[0].municipio_atendimento = TEST_MUNICIPIO_GLOBAL;
    estado->registros[0].servico = CONSULTA;
    estado->registros[0].status = REGISTRO_PENDENTE;
    assert(reconstruir_indice_registros(estado) == 0);
    assert(salvar_estado_municipal(caminho, estado) == 0);
}

static void liberar_estado_teste(struct estado_municipal *estado)
{
    free(estado->registros);
    free(estado->pendentes);
    free(estado->indice_hash_registros);
    memset(estado, 0, sizeof(*estado));
}

static void testar_reserva_herdada(int status_rpc)
{
    char diretorio[] = "/tmp/datasus-municipal-cycle-XXXXXX";
    char caminho[PATH_MAX];
    struct estado_municipal original;
    struct estado_municipal recuperado;
    uint32_t id_operacao;

    assert(mkdtemp(diretorio) != NULL);
    assert(snprintf(caminho, sizeof(caminho), "%s/municipio_300.bin",
                    diretorio) > 0);
    memset(&recuperado, 0, sizeof(recuperado));
    preparar_estado_com_pendente(&original, 1u, caminho);
    id_operacao = original.pendentes[0].id_operacao;

    estado_rpc_municipal = &original;
    codigo_rpc_municipio = TEST_MUNICIPIO_GLOBAL;
    assert(snprintf(caminho_rpc_estoque, sizeof(caminho_rpc_estoque), "%s",
                    caminho) > 0);

    /* A cota livre nova é zero; a unidade ainda reservada continua no total. */
    assert(aplicar_cota_municipal_rpc(700u, TEST_MUNICIPIO_GLOBAL,
                                      0u, 50u, 0u, 0u) == 0);
    assert(original.estoque.estoque_disponivel[CONSULTA] == 1);
    assert(original.estoque.estoque_reservado[CONSULTA] == 1);
    assert(original.pendentes[0].reservado[0] ==
           FLAG_RESERVA_CICLO_ANTERIOR);

    /* A marca atravessa a gravação e a recarga do arquivo binário municipal. */
    assert(carregar_estado_municipal(caminho, &recuperado) == 0);
    assert(recuperado.pendentes[0].reservado[0] ==
           FLAG_RESERVA_CICLO_ANTERIOR);
    assert(recuperado.estoque.estoque_disponivel[CONSULTA] == 1);
    assert(recuperado.estoque.estoque_reservado[CONSULTA] == 1);

    estado_rpc_municipal = &recuperado;
    rpc_status_teste = status_rpc;
    assert(sincronizar_pendentes(TEST_ESTADO, &recuperado, caminho) == 0);
    assert(recuperado.estoque.quantidade_pendentes == 0u);
    assert(recuperado.estoque.estoque_reservado[CONSULTA] == 0);
    /* Tanto confirmação quanto rejeição encerram a unidade herdada; nenhuma
     * delas transforma a reserva anterior em cota livre do novo ciclo. */
    assert(recuperado.estoque.estoque_disponivel[CONSULTA] == 0);
    assert(recuperado.registros[0].status ==
           (status_rpc == DATASUS_RPC_PROCESSED
                ? REGISTRO_SINCRONIZADO : REGISTRO_REJEITADO));
    assert(localizar_registro_servico(&recuperado, id_operacao) != NULL);

    estado_rpc_municipal = NULL;
    liberar_estado_teste(&original);
    liberar_estado_teste(&recuperado);
    assert(unlink(caminho) == 0);
    assert(rmdir(diretorio) == 0);
}

static void testar_rejeicao_no_ciclo_corrente(void)
{
    char diretorio[] = "/tmp/datasus-municipal-current-cycle-XXXXXX";
    char caminho[PATH_MAX];
    struct estado_municipal estado;
    uint32_t id;

    assert(mkdtemp(diretorio) != NULL);
    assert(snprintf(caminho, sizeof(caminho), "%s/municipio_300.bin",
                    diretorio) > 0);
    memset(&estado, 0, sizeof(estado));
    estado.estoque.marca = MARCA_ESTOQUE;
    estado.estoque.versao = VERSAO_ESTOQUE;
    estado.estoque.estoque_disponivel[CONSULTA] = 42;
    estado.estoque.estoque_disponivel[VACINA] = 50;
    estado.estoque.quantidade_pendentes = 1u;
    estado.estoque.quantidade_registros = 1u;
    estado.estoque.proxima_sequencia = 2u;
    estado.estoque.proximo_id_registro = 2u;
    estado.pendentes = calloc(1u, sizeof(*estado.pendentes));
    estado.registros = calloc(1u, sizeof(*estado.registros));
    assert(estado.pendentes != NULL && estado.registros != NULL);
    assert(datasus_transaction_id_make(TEST_MUNICIPIO_GLOBAL, 1u, &id) == 0);
    estado.pendentes[0].id_operacao = id;
    estado.pendentes[0].id_usuario = make_user_id(556u, TEST_ESTADO,
                                                   TEST_MUNICIPIO_GLOBAL);
    estado.pendentes[0].municipio_atendimento = TEST_MUNICIPIO_GLOBAL;
    estado.pendentes[0].servico = CONSULTA;
    estado.registros[0].id_registro = 1u;
    estado.registros[0].id_operacao = id;
    estado.registros[0].id_usuario = estado.pendentes[0].id_usuario;
    estado.registros[0].municipio_atendimento = TEST_MUNICIPIO_GLOBAL;
    estado.registros[0].servico = CONSULTA;
    estado.registros[0].status = REGISTRO_PENDENTE;
    assert(reconstruir_indice_registros(&estado) == 0);
    assert(reconstruir_reservas(&estado) == 0);
    assert(salvar_estado_municipal(caminho, &estado) == 0);

    estado_rpc_municipal = &estado;
    codigo_rpc_municipio = TEST_MUNICIPIO_GLOBAL;
    assert(snprintf(caminho_rpc_estoque, sizeof(caminho_rpc_estoque), "%s",
                    caminho) > 0);
    rpc_status_teste = DATASUS_RPC_REJECTED;
    /* Marcador zero identifica uma reserva criada após o último repasse. */
    assert(estado.pendentes[0].reservado[0] == 0u);
    assert(sincronizar_pendentes(TEST_ESTADO, &estado, caminho) == 0);
    assert(estado.estoque.estoque_disponivel[CONSULTA] == 42);
    assert(estado.estoque.estoque_reservado[CONSULTA] == 0);
    assert(estado.estoque.quantidade_pendentes == 0u);

    estado_rpc_municipal = NULL;
    liberar_estado_teste(&estado);
    assert(unlink(caminho) == 0);
    assert(rmdir(diretorio) == 0);
}

int main(void)
{
    testar_reserva_herdada(DATASUS_RPC_PROCESSED);
    testar_reserva_herdada(DATASUS_RPC_REJECTED);
    testar_rejeicao_no_ciclo_corrente();
    puts("test_municipality_cycle_reservations: OK (marcador persistente, commit/rejeição herdada e rejeição no ciclo corrente)");
    return 0;
}
