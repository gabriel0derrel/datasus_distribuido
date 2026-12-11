#define _POSIX_C_SOURCE 200809L
/* Exercita o caminho de persistência/contabilização do Estado sem depender de
 * rpcbind. A bateria de integração separada valida o transporte ONC RPC real. */
#define main datasus_estado_main
#include "../estado/estado.c"
#undef main

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <unistd.h>

static uint32_t divida_municipal(const struct datasus_municipal_debt_stack *stack,
                                 uint8_t estado, uint16_t municipio,
                                 enum servico servico)
{
    size_t i;
    for (i = 0u; i < stack->size; ++i)
        if (stack->items[i].debtor_state == estado &&
            stack->items[i].debtor_municipality_global == municipio)
            return stack->items[i].quantity[(unsigned int)servico];
    return 0u;
}

static void criar_ambiente(struct dados_estado *dados, char diretorio[])
{
    assert(mkdtemp(diretorio) != NULL);
    memset(dados, 0, sizeof(*dados));
    assert(snprintf(dados->caminho_estado, sizeof(dados->caminho_estado),
                    "%s/estado.bin", diretorio) > 0);
    assert(snprintf(dados->caminho_transacoes,
                    sizeof(dados->caminho_transacoes),
                    "%s/transacoes.bin", diretorio) > 0);
    dados->proxima_ordem_transacao = 1u;
    estado_rpc_dados = dados;
    estado_rpc_id = 3u;
}

static void finalizar_ambiente(struct dados_estado *dados,
                               const char *diretorio)
{
    estado_rpc_dados = NULL;
    free(dados->transacoes);
    free(dados->fila_rpc_pendente);
    free(dados->indice_hash_transacoes);
    datasus_debt_stack_destroy(&dados->dividas_municipais);
    datasus_debt_stack_destroy(&dados->corte.dividas_municipais);
    assert(unlink(dados->caminho_estado) == 0);
    assert(unlink(dados->caminho_transacoes) == 0);
    assert(rmdir(diretorio) == 0);
}

static uint32_t id_operacao(uint16_t municipio, uint32_t sequencia)
{
    uint32_t id = 0u;
    assert(datasus_transaction_id_make(municipio, sequencia, &id) == 0);
    return id;
}

static void enviar_e_processar(struct dados_estado *dados,
                               uint16_t prestador, uint32_t operacao,
                               uint64_t usuario, uint8_t servico)
{
    uint32_t resultado = UINT32_MAX;
    assert(estado_registrar_rpc(operacao, usuario, prestador, servico) ==
           DATASUS_RPC_PENDING);
    assert(dados->quantidade_fila_rpc > 0u);
    assert(dados->fila_rpc_pendente[dados->quantidade_fila_rpc - 1u].id_operacao == operacao);
    assert(estado_consultar_rpc(operacao, prestador, &resultado) ==
           DATASUS_RPC_PENDING);
    assert(processar_fila_rpc_pendente(dados, estado_rpc_id) == 1);
    assert(estado_consultar_rpc(operacao, prestador, &resultado) ==
           DATASUS_RPC_PROCESSED);
    assert(resultado == 0u);
}

static void testar_migracao_fila_v2_para_registros_completos(void)
{
    char diretorio[] = "/tmp/datasus-state-fifo-v2-XXXXXX";
    struct dados_estado dados;
    struct cabecalho_transacoes_estado cabecalho;
    struct transacao_rpc_estado registro;
    uint32_t id_fila;
    uint8_t buffer[sizeof(cabecalho) + sizeof(registro) + sizeof(id_fila)];
    struct stat info;
    int fd;
    uint32_t prefixo[2];

    criar_ambiente(&dados, diretorio);
    id_fila = id_operacao(30u, 1u);
    memset(&cabecalho, 0, sizeof(cabecalho));
    cabecalho.marca = MARCA_TRANSACOES_ESTADO;
    cabecalho.versao = VERSAO_TRANSACOES_ESTADO_V2;
    cabecalho.quantidade_historico = 1u;
    cabecalho.quantidade_fila = 1u;
    cabecalho.proxima_ordem = 2u;
    memset(&registro, 0, sizeof(registro));
    registro.id_operacao = id_fila;
    registro.municipio = 30u;
    registro.servico = VACINA;
    registro.status = DATASUS_RPC_PENDING;
    registro.id_usuario = make_user_id(123u, 4u, 40u);
    registro.ordem_chegada = 1u;
    memcpy(buffer, &cabecalho, sizeof(cabecalho));
    memcpy(buffer + sizeof(cabecalho), &registro, sizeof(registro));
    memcpy(buffer + sizeof(cabecalho) + sizeof(registro), &id_fila,
           sizeof(id_fila));
    assert(save_file_atomic(dados.caminho_transacoes, buffer, sizeof(buffer)) == 0);

    assert(carregar_transacoes_estado(&dados) == 0);
    assert(dados.quantidade_transacoes == 1u);
    assert(dados.quantidade_fila_rpc == 1u);
    assert(dados.fila_rpc_pendente[0].id_operacao == id_fila);
    assert(dados.fila_rpc_pendente[0].municipio_solicitante_global == 30u);
    assert(dados.fila_rpc_pendente[0].id_usuario == registro.id_usuario);
    assert(dados.fila_rpc_pendente[0].servico == VACINA);
    assert(dados.fila_rpc_pendente[0].estado_origem == 4u);
    assert(dados.fila_rpc_pendente[0].municipio_origem_global == 40u);
    assert(dados.fila_rpc_pendente[0].status == DATASUS_RPC_PENDING);
    assert(dados.fila_rpc_pendente[0].ordem_chegada == 1u);

    fd = open(dados.caminho_transacoes, O_RDONLY);
    assert(fd >= 0);
    assert(fstat(fd, &info) == 0);
    assert(read(fd, prefixo, sizeof(prefixo)) == (ssize_t)sizeof(prefixo));
    assert(close(fd) == 0);
    assert(prefixo[1] == VERSAO_TRANSACOES_ESTADO);
    assert(info.st_size == (off_t)(sizeof(cabecalho) + sizeof(registro) +
                                   sizeof(struct requisicao_rpc_pendente)));
    assert(save_file_atomic(dados.caminho_estado, "", 0u) == 0);
    finalizar_ambiente(&dados, diretorio);
}

static void testar_rejeicao_nao_bloqueia_sequencia(void)
{
    char diretorio[] = "/tmp/datasus-state-rejected-sequence-XXXXXX";
    struct dados_estado dados;
    uint32_t rejeitada;
    uint32_t seguinte;
    uint32_t resultado = 0u;
    uint16_t prestador = 34u;
    uint16_t origem = 35u;
    unsigned int local_prestador;
    uint64_t usuario = make_user_id(900u, estado_rpc_id, origem);

    criar_ambiente(&dados, diretorio);
    assert(datasus_municipality_local_index(estado_rpc_id, prestador,
                                             &local_prestador));
    /* Força uma rejeição definitiva por limite aritmético no crédito
     * intraestadual do Município prestador. */
    dados.compensacoes.dividas_intraestaduais[
        local_prestador * SERVICE_COUNT + CONSULTA] = INT64_MAX;
    rejeitada = id_operacao(prestador, 1u);
    assert(estado_registrar_rpc(rejeitada, usuario, prestador, CONSULTA) ==
           DATASUS_RPC_PENDING);
    assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 0);
    assert(estado_consultar_rpc(rejeitada, prestador, &resultado) ==
           DATASUS_RPC_REJECTED);
    assert(resultado == (uint32_t)ERANGE);
    assert(dados.ultima_sequencia[local_prestador] == 1u);
    assert(dados.quantidade_fila_rpc == 0u);

    /* Simula a janela de queda após a rejeição ter sido persistida no diário,
     * mas antes de confiar no watermark do snapshot principal. */
    dados.ultima_sequencia[local_prestador] = 0u;
    free(dados.transacoes);
    free(dados.fila_rpc_pendente);
    free(dados.indice_hash_transacoes);
    dados.transacoes = NULL;
    dados.fila_rpc_pendente = NULL;
    dados.indice_hash_transacoes = NULL;
    dados.quantidade_transacoes = 0u;
    dados.quantidade_fila_rpc = 0u;
    dados.capacidade_fila_rpc = 0u;
    dados.capacidade_indice_transacoes = 0u;
    assert(carregar_transacoes_estado(&dados) == 0);
    assert(reconciliar_sequencias_transacoes(&dados, estado_rpc_id) == 0);
    assert(dados.ultima_sequencia[local_prestador] == 1u);

    /* A próxima operação do mesmo Município usa a sequência seguinte e não
     * fica presa pela transação anterior rejeitada. */
    dados.compensacoes.dividas_intraestaduais[
        local_prestador * SERVICE_COUNT + CONSULTA] = 0;
    seguinte = id_operacao(prestador, 2u);
    assert(estado_registrar_rpc(seguinte, usuario, prestador, CONSULTA) ==
           DATASUS_RPC_PENDING);
    assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 1);
    assert(estado_consultar_rpc(seguinte, prestador, &resultado) ==
           DATASUS_RPC_PROCESSED);
    assert(resultado == 0u);
    assert(dados.ultima_sequencia[local_prestador] == 2u);

    finalizar_ambiente(&dados, diretorio);
}

static void testar_origem_invalida_e_rejeicao_persistida(void)
{
    char diretorio[] = "/tmp/datasus-state-invalid-origin-XXXXXX";
    struct dados_estado dados;
    uint16_t prestador = 34u;
    unsigned int local_prestador;
    uint64_t usuario_origem_invalida;
    uint32_t rejeitada = id_operacao(prestador, 1u);
    uint32_t seguinte = id_operacao(prestador, 2u);
    uint32_t resultado = 0u;

    criar_ambiente(&dados, diretorio);
    assert(datasus_municipality_local_index(estado_rpc_id, prestador,
                                             &local_prestador));
    /* O Estado codificado no usuário é 3, mas o Município global 40 está
     * configurado em outro Estado. A requisição deve ser aceita inicialmente
     * como PENDENTE e receber rejeição definitiva persistida no processamento,
     * em vez de desaparecer antes de entrar no histórico. */
    usuario_origem_invalida = make_user_id(901u, estado_rpc_id, 40u);
    assert(user_state_id(usuario_origem_invalida) == estado_rpc_id);
    assert(user_municipality_id(usuario_origem_invalida) == 40u);
    assert(!datasus_municipality_local_index(estado_rpc_id, 40u, NULL));

    assert(estado_registrar_rpc(rejeitada, usuario_origem_invalida,
                                prestador, CONSULTA) == DATASUS_RPC_PENDING);
    assert(dados.quantidade_fila_rpc == 1u);
    assert(localizar_transacao_rpc(&dados, rejeitada) != NULL);
    assert(localizar_transacao_rpc(&dados, rejeitada)->status ==
           DATASUS_RPC_PENDING);
    assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 0);
    assert(dados.quantidade_fila_rpc == 0u);
    assert(estado_consultar_rpc(rejeitada, prestador, &resultado) ==
           DATASUS_RPC_REJECTED);
    assert(resultado == (uint32_t)EINVAL);
    assert(dados.ultima_sequencia[local_prestador] == 1u);

    /* A rejeição precisa sobreviver à recarga e reconstruir a sequência. */
    dados.ultima_sequencia[local_prestador] = 0u;
    free(dados.transacoes);
    free(dados.fila_rpc_pendente);
    free(dados.indice_hash_transacoes);
    dados.transacoes = NULL;
    dados.fila_rpc_pendente = NULL;
    dados.indice_hash_transacoes = NULL;
    dados.quantidade_transacoes = 0u;
    dados.quantidade_fila_rpc = 0u;
    dados.capacidade_fila_rpc = 0u;
    dados.capacidade_indice_transacoes = 0u;
    assert(carregar_transacoes_estado(&dados) == 0);
    assert(reconciliar_sequencias_transacoes(&dados, estado_rpc_id) == 0);
    assert(dados.ultima_sequencia[local_prestador] == 1u);
    assert(estado_consultar_rpc(rejeitada, prestador, &resultado) ==
           DATASUS_RPC_REJECTED);
    assert(resultado == (uint32_t)EINVAL);

    /* A sequência subsequente deve continuar utilizável após a rejeição. */
    assert(estado_registrar_rpc(seguinte, make_user_id(902u, estado_rpc_id,
                                prestador), prestador, CONSULTA) ==
           DATASUS_RPC_PENDING);
    assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 1);
    assert(estado_consultar_rpc(seguinte, prestador, &resultado) ==
           DATASUS_RPC_PROCESSED);

    finalizar_ambiente(&dados, diretorio);
}

static void testar_calculo_iterativo_sem_cache_de_cotas(void)
{
    struct corte_mensal corte;
    uint32_t totais[SERVICE_COUNT] = {440u, 500u};
    int resultado;

    memset(&corte, 0, sizeof(corte));
    /* Saldos intraestaduais se anulam: +5 para o Município 0 e -5 para o 1. */
    corte.compensacoes.dividas_intraestaduais[0 * SERVICE_COUNT + CONSULTA] = 5;
    corte.compensacoes.dividas_intraestaduais[1 * SERVICE_COUNT + CONSULTA] = -5;
    /* Créditos e débitos interestaduais também se anulam no serviço vacina. */
    corte.compensacoes.creditos_interestaduais[2][VACINA] = 4u;
    corte.debitos_municipais_recebidos[3][VACINA] = 4u;
    /* Uma obrigação anterior de 60 sobre a base 50 gera obrigação nova 5
     * após o crédito intraestadual de 5: saldo final -5. */
    corte.obrigacoes_municipais[0][CONSULTA] = 60u;

    resultado = preparar_cotas(&corte, 3u, totais);
    assert(resultado == 0);
    assert(corte.plano_pronto == 1u);
    assert(corte.totais[CONSULTA] == 440u);
    assert(corte.totais[VACINA] == 500u);
    assert(corte.novas_obrigacoes[0][CONSULTA] == 5u);
    assert(corte.novas_obrigacoes[1][CONSULTA] == 0u);
    assert(corte.novas_obrigacoes[2][VACINA] == 0u);
    assert(corte.novas_obrigacoes[3][VACINA] == 0u);
}


static void testar_ack_estadual_independente_da_distribuicao_municipal(void)
{
    char diretorio[] = "/tmp/datasus-state-ack-independent-XXXXXX";
    struct dados_estado dados;
    struct frame requisicao;
    struct frame resposta;
    int canais[2];
    uint8_t corpo[28] = {0};

    criar_ambiente(&dados, diretorio);
    dados.corte.ativo = 1u;
    dados.corte.id_ciclo = 777u;
    write_u64(corpo, 777u);
    write_u32(corpo + 8u, 500u);
    write_u32(corpo + 12u, 500u);
    write_u32(corpo + 16u, 0u);
    write_u32(corpo + 20u, 0u);
    write_u32(corpo + 24u, 0u);
    requisicao.type = MSG_FED_ALLOCATION;
    requisicao.length = sizeof(corpo);
    requisicao.body = corpo;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(atender_federacao(&dados, estado_rpc_id, canais[0],
                             &requisicao) == 0);
    assert(recv_frame(canais[1], &resposta) == 1);
    assert(resposta.type == MSG_STATE_ALLOCATION_ACK);
    assert(resposta.length == 9u);
    assert(read_u64(resposta.body) == 777u);
    assert(resposta.body[8] == 1u);
    assert(dados.corte.plano_pronto == 1u);
    assert(dados.corte.municipios_enviados == 0u);
    assert(dados.corte.municipios_confirmados == 0u);

    free_frame(&resposta);
    close(canais[0]);
    close(canais[1]);
    assert(save_file_atomic(dados.caminho_transacoes, "", 0u) == 0);
    finalizar_ambiente(&dados, diretorio);
}

int main(void)
{
    char diretorio[] = "/tmp/datasus-state-tx-XXXXXX";
    struct dados_estado dados;
    uint32_t proprio;
    uint32_t entre_municipios;
    uint32_t interestadual;
    uint32_t resultado = 0u;
    uint64_t usuario_proprio;
    uint64_t usuario_mesmo_estado;
    uint64_t usuario_outro_estado;

    testar_calculo_iterativo_sem_cache_de_cotas();
    testar_ack_estadual_independente_da_distribuicao_municipal();
    testar_origem_invalida_e_rejeicao_persistida();
    testar_migracao_fila_v2_para_registros_completos();

    criar_ambiente(&dados, diretorio);
    usuario_proprio = make_user_id(42u, estado_rpc_id, 30u);
    usuario_mesmo_estado = make_user_id(43u, estado_rpc_id, 30u);
    usuario_outro_estado = make_user_id(44u, 4u, 40u);

    /* Próprio Município: atendimento concluído sem crédito/débito municipal. */
    proprio = id_operacao(30u, 1u);
    enviar_e_processar(&dados, 30u, proprio, usuario_proprio, CONSULTA);
    assert(dados.ultima_sequencia[0] == 1u);
    assert(dados.compensacoes.dividas_intraestaduais[0 * SERVICE_COUNT + CONSULTA] == 0);
    assert(dados.dividas[debt_index(estado_rpc_id, CONSULTA)] == 0);
    assert(divida_municipal(&dados.dividas_municipais, 3u, 30u, CONSULTA) == 0u);

    /* Repetição do mesmo payload é idempotente; payload diferente é rejeitado. */
    assert(estado_registrar_rpc(proprio, usuario_proprio, 30u, CONSULTA) ==
           DATASUS_RPC_PROCESSED);
    assert(estado_registrar_rpc(proprio, usuario_mesmo_estado, 30u, CONSULTA) ==
           DATASUS_RPC_REJECTED);
    assert(dados.ultima_sequencia[0] == 1u);
    assert(dados.compensacoes.dividas_intraestaduais[0 * SERVICE_COUNT + CONSULTA] == 0);

    /* Outro Município do mesmo Estado: crédito e débito intraestadual opostos. */
    entre_municipios = id_operacao(31u, 1u);
    enviar_e_processar(&dados, 31u, entre_municipios,
                       usuario_mesmo_estado, VACINA);
    assert(dados.compensacoes.dividas_intraestaduais[1 * SERVICE_COUNT + VACINA] == 1);
    assert(dados.compensacoes.dividas_intraestaduais[0 * SERVICE_COUNT + VACINA] == -1);

    /* Outro Estado: vetor interestadual, dívida municipal e crédito prestador. */
    interestadual = id_operacao(32u, 1u);
    enviar_e_processar(&dados, 32u, interestadual,
                       usuario_outro_estado, CONSULTA);
    assert(dados.dividas[debt_index(4u, CONSULTA)] == 1);
    assert(divida_municipal(&dados.dividas_municipais, 4u, 40u, CONSULTA) == 1u);
    assert(dados.compensacoes.creditos_interestaduais[2][CONSULTA] == 1u);

    /* Durante o corte mensal, o Estado retorna PENDENTE e só processa após
     * liberar o corte, preservando a ordem persistida de chegada. */
    dados.corte.ativo = 1u;
    {
        uint32_t fila_a = id_operacao(33u, 1u);
        uint32_t fila_b = id_operacao(33u, 2u);
        uint64_t usuario_a = make_user_id(45u, estado_rpc_id, 30u);
        uint64_t usuario_b = make_user_id(46u, estado_rpc_id, 31u);
        uint64_t ordem_a;
        uint64_t ordem_b;
        assert(estado_registrar_rpc(fila_a, usuario_a, 33u, CONSULTA) ==
               DATASUS_RPC_PENDING);
        assert(estado_registrar_rpc(fila_b, usuario_b, 33u, VACINA) ==
               DATASUS_RPC_PENDING);
        ordem_a = localizar_transacao_rpc(&dados, fila_a)->ordem_chegada;
        ordem_b = localizar_transacao_rpc(&dados, fila_b)->ordem_chegada;
        assert(ordem_a < ordem_b);
        /* O histórico completo e a FIFO pendente são persistidos como duas
         * seções distintas e devem sobreviver a uma recarga independente. */
        {
            struct dados_estado recarregado;
            memset(&recarregado, 0, sizeof(recarregado));
            (void)snprintf(recarregado.caminho_transacoes,
                           sizeof(recarregado.caminho_transacoes), "%s",
                           dados.caminho_transacoes);
            assert(salvar_transacoes_estado(&dados) == 0);
            assert(carregar_transacoes_estado(&recarregado) == 0);
            assert(recarregado.quantidade_transacoes ==
                   dados.quantidade_transacoes);
            assert(recarregado.quantidade_fila_rpc == 2u);
            assert(recarregado.fila_rpc_pendente[0].id_operacao == fila_a);
            assert(recarregado.fila_rpc_pendente[0].municipio_solicitante_global == 33u);
            assert(recarregado.fila_rpc_pendente[0].servico == CONSULTA);
            assert(recarregado.fila_rpc_pendente[0].estado_origem == 3u);
            assert(recarregado.fila_rpc_pendente[0].municipio_origem_global == 30u);
            assert(recarregado.fila_rpc_pendente[0].id_usuario == usuario_a);
            assert(recarregado.fila_rpc_pendente[0].status == DATASUS_RPC_PENDING);
            assert(recarregado.fila_rpc_pendente[0].ordem_chegada == ordem_a);
            assert(recarregado.fila_rpc_pendente[1].id_operacao == fila_b);
            assert(recarregado.fila_rpc_pendente[1].municipio_origem_global == 31u);
            assert(localizar_transacao_rpc(&recarregado, fila_a)->status ==
                   DATASUS_RPC_PENDING);
            free(recarregado.transacoes);
            free(recarregado.fila_rpc_pendente);
            free(recarregado.indice_hash_transacoes);
        }
        assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 0);
        assert(estado_consultar_rpc(fila_a, 33u, &resultado) ==
               DATASUS_RPC_PENDING);
        dados.corte.ativo = 0u;
        assert(processar_fila_rpc_pendente(&dados, estado_rpc_id) == 2);
        assert(estado_consultar_rpc(fila_a, 33u, &resultado) ==
               DATASUS_RPC_PROCESSED);
        assert(estado_consultar_rpc(fila_b, 33u, &resultado) ==
               DATASUS_RPC_PROCESSED);
        assert(dados.quantidade_fila_rpc == 0u);
        assert(localizar_transacao_rpc(&dados, fila_a)->status ==
               DATASUS_RPC_PROCESSED);
        assert(localizar_transacao_rpc(&dados, fila_b)->status ==
               DATASUS_RPC_PROCESSED);
        assert(salvar_transacoes_estado(&dados) == 0);
    }

    finalizar_ambiente(&dados, diretorio);
    puts("test_state_transactions: OK (próprio Município, intra/interestadual, "
         "idempotência, FIFO, persistência, rejeição recuperável, consulta de status "
         "e cálculo iterativo contábil)");
    return 0;
}
