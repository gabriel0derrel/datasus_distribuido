#define _POSIX_C_SOURCE 200809L
#define main datasus_federacao_program_main
#include "../federacao/federacao.c"
#undef main

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void iniciar_fixture(const char *diretorio,
                            struct dados_federacao *dados,
                            const void *fixture, size_t tamanho)
{
    char subdiretorio[PATH_MAX];
    char caminho[PATH_MAX];
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/federacao",
                    diretorio) > 0);
    assert(ensure_directory(subdiretorio) == 0);
    assert(snprintf(caminho, sizeof(caminho), "%s/repasse_persistente.bin",
                    subdiretorio) > 0);
    assert(save_file_atomic(caminho, fixture, tamanho) == 0);
    memset(dados, 0, sizeof(*dados));
}

static void terminar_fixture(const char *diretorio,
                             struct dados_federacao *dados)
{
    char subdiretorio[PATH_MAX];
    destruir_pilhas_repasse(&dados->repasse);
    assert(unlink(dados->caminho_repasse) == 0);
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/federacao",
                    diretorio) > 0);
    assert(rmdir(subdiretorio) == 0);
    assert(rmdir(diretorio) == 0);
}

static void verificar_deadline_migrado(const struct diario_repasse_federacao *repasse)
{
    uint64_t agora = (uint64_t)time(NULL);
    assert(repasse->marca == MARCA_REPASSE_FEDERACAO);
    assert(repasse->versao == VERSAO_REPASSE_FEDERACAO);
    assert(repasse->ativo == 1u);
    assert(repasse->prazo_retorno_unix >= agora + 235u);
    assert(repasse->prazo_retorno_unix <= agora + 241u);
}

static void testar_migracao_v4(void)
{
    char diretorio[] = "/tmp/datasus-fed-v4-XXXXXX";
    struct diario_repasse_federacao_v4 antigo;
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V4;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_COLETA;
    antigo.estados_participantes = UINT32_C(0x3);
    antigo.estados_coletados = UINT32_C(0x1);
    antigo.prazo_retorno_unix = (uint64_t)time(NULL) + 240u;
    antigo.proximo_ciclo = 402u;
    antigo.ciclo_atual = 401u;
    antigo.ultimo_ciclo_concluido = 400u;
    antigo.tabelas[0][debt_index(1u, VACINA)] = 17;
    antigo.dividas_municipais[0][10][VACINA] = 17u;
    antigo.obrigacoes_municipais[0][CONSULTA] = 9u;
    antigo.cotas[0][CONSULTA] = 491u;
    antigo.debitos_municipais[1][10][CONSULTA] = 6u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    verificar_deadline_migrado(&dados.repasse);
    assert(dados.repasse.dividas_estaduais[debt_index(0u, VACINA)] == 17);
    assert(dados.repasse.dividas_estaduais[debt_index(1u, VACINA)] == -17);
    assert(dados.repasse.pilha_dividas_interestaduais.size == 1u);
    assert(dados.repasse.pilha_dividas_municipais_recebidas.size == 1u);
    assert(dados.repasse.debitos_municipais_agrupados.size == 1u);
    assert(dados.repasse.estados[0].obrigacoes_municipais[CONSULTA] == 9u);
    assert(dados.repasse.estados[0].cotas[CONSULTA] == 491u);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.versao == VERSAO_REPASSE_FEDERACAO);
    assert(recarregado.repasse.pilha_dividas_interestaduais.size == 1u);
    assert(recarregado.repasse.pilha_dividas_municipais_recebidas.size == 1u);
    assert(recarregado.repasse.debitos_municipais_agrupados.size == 1u);
    destruir_pilhas_repasse(&recarregado.repasse);
    terminar_fixture(diretorio, &dados);
}

static void testar_migracao_v3(void)
{
    char diretorio[] = "/tmp/datasus-fed-v3-XXXXXX";
    struct diario_repasse_federacao_v3 antigo;
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V3;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_COLETA;
    antigo.estados_participantes = UINT32_C(0x3);
    antigo.estados_coletados = UINT32_C(0x1);
    antigo.estados_confirmados = 0u;
    antigo.proximo_ciclo = 102u;
    antigo.ciclo_atual = 101u;
    antigo.ultimo_ciclo_concluido = 100u;
    antigo.tabelas[0][debt_index(1u, CONSULTA)] = 33;
    antigo.obrigacoes_municipais[0][CONSULTA] = 4u;
    antigo.dividas_municipais[0][10][CONSULTA] = 33u;
    antigo.cotas[0][CONSULTA] = 529u;
    antigo.deficit_estadual[0][VACINA] = 7u;
    antigo.debitos_municipais[0][0][VACINA] = 3u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    verificar_deadline_migrado(&dados.repasse);
    assert(dados.repasse.fase == FASE_REPASSE_COLETA);
    assert(dados.repasse.estados_participantes == UINT32_C(0x3));
    assert(dados.repasse.estados_coletados == UINT32_C(0x1));
    assert(dados.repasse.dividas_estaduais[debt_index(0u, CONSULTA)] == 33);
    assert(dados.repasse.dividas_estaduais[debt_index(1u, CONSULTA)] == -33);
    assert(dados.repasse.estados[0].obrigacoes_municipais[CONSULTA] == 4u);
    assert(dados.repasse.pilha_dividas_interestaduais.size == 1u);
    assert(dados.repasse.pilha_dividas_interestaduais.items[0].estado_credor == 0u);
    assert(dados.repasse.pilha_dividas_interestaduais.items[0].estado_devedor == 1u);
    assert(dados.repasse.pilha_dividas_municipais_recebidas.size == 1u);
    assert(dados.repasse.pilha_dividas_municipais_recebidas.items[0].municipio_global_devedor == 10u);
    assert(dados.repasse.pilha_dividas_municipais_recebidas.items[0].quantidade[CONSULTA] == 33u);
    assert(dados.repasse.estados[0].cotas[CONSULTA] == 529u);
    assert(dados.repasse.estados[0].deficit_estadual[VACINA] == 7u);
    assert(dados.repasse.debitos_municipais_agrupados.size == 1u);
    assert(dados.repasse.debitos_municipais_agrupados.items[0].debtor_municipality_global == 0u);
    assert(dados.repasse.debitos_municipais_agrupados.items[0].quantity[VACINA] == 3u);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.versao == VERSAO_REPASSE_FEDERACAO);
    assert(recarregado.repasse.estados_coletados == UINT32_C(0x1));
    assert(recarregado.repasse.pilha_dividas_interestaduais.size == 1u);
    assert(recarregado.repasse.pilha_dividas_municipais_recebidas.size == 1u);
    destruir_pilhas_repasse(&recarregado.repasse);
    terminar_fixture(diretorio, &dados);
}

static void testar_migracao_v2(void)
{
    char diretorio[] = "/tmp/datasus-fed-v2-XXXXXX";
    struct diario_repasse_federacao_v2 antigo;
    struct dados_federacao dados;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V2;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_DISTRIBUICAO;
    antigo.estados_participantes = UINT32_C(0x1);
    antigo.estados_coletados = UINT32_C(0x1);
    antigo.estados_confirmados = 0u;
    antigo.proximo_ciclo = 202u;
    antigo.ciclo_atual = 201u;
    antigo.ultimo_ciclo_concluido = 200u;
    /* v2 sem dívida estadual é migrável: não havia pilha municipal no layout. */
    antigo.cotas[0][VACINA] = 512u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    verificar_deadline_migrado(&dados.repasse);
    assert(dados.repasse.fase == FASE_REPASSE_DISTRIBUICAO);
    assert(dados.repasse.dividas_estaduais[debt_index(0u, VACINA)] == 0);
    assert(dados.repasse.dividas_estaduais[debt_index(1u, VACINA)] == 0);
    assert(dados.repasse.estados[0].cotas[VACINA] == 512u);
    assert(dados.repasse.estados[0].obrigacoes_municipais[CONSULTA] == 0u);
    terminar_fixture(diretorio, &dados);
}

static void testar_migracao_v1(void)
{
    char diretorio[] = "/tmp/datasus-fed-v1-XXXXXX";
    struct diario_repasse_federacao_v1 antigo;
    struct dados_federacao dados;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = 1u;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_COLETA;
    antigo.estados_participantes = UINT32_C(0x4);
    antigo.estados_coletados = 0u;
    antigo.proximo_ciclo = 302u;
    antigo.ciclo_atual = 301u;
    antigo.ultimo_ciclo_concluido = 300u;
    /* v1 sem dívidas é migrável; o formato antigo não continha detalhes municipais. */
    antigo.cotas[2][CONSULTA] = 600u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    verificar_deadline_migrado(&dados.repasse);
    assert(dados.repasse.fase == FASE_REPASSE_COLETA);
    assert(dados.repasse.dividas_estaduais[debt_index(2u, CONSULTA)] == 0);
    assert(dados.repasse.dividas_estaduais[debt_index(0u, CONSULTA)] == 0);
    assert(dados.repasse.estados[2].cotas[CONSULTA] == 600u);
    assert(dados.repasse.pilha_dividas_municipais_recebidas.size == 0u);
    terminar_fixture(diretorio, &dados);
}




static void testar_rejeicao_v2_com_divida_sem_detalhe_municipal(void)
{
    char diretorio[] = "/tmp/datasus-fed-v2-sem-municipio-XXXXXX";
    struct diario_repasse_federacao_v2 antigo;
    struct diario_repasse_federacao_v2 preservado;
    struct dados_federacao dados;
    char caminho[PATH_MAX];
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V2;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_DISTRIBUICAO;
    antigo.estados_participantes = UINT32_C(0x3);
    antigo.estados_coletados = UINT32_C(0x3);
    antigo.proximo_ciclo = 902u;
    antigo.ciclo_atual = 901u;
    antigo.ultimo_ciclo_concluido = 900u;
    antigo.tabelas[0][debt_index(1u, CONSULTA)] = 7;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    errno = 0;
    assert(carregar_diario_federacao(&dados, diretorio) == -1);
    assert(errno == ENOTSUP);
    assert(snprintf(caminho, sizeof(caminho), "%s/federacao/repasse_persistente.bin",
                    diretorio) > 0);
    assert(load_file_exact(caminho, &preservado, sizeof(preservado)) == 1);
    assert(memcmp(&preservado, &antigo, sizeof(antigo)) == 0);
    terminar_fixture(diretorio, &dados);
}

static void testar_rejeicao_v1_com_divida_sem_detalhe_municipal(void)
{
    char diretorio[] = "/tmp/datasus-fed-v1-sem-municipio-XXXXXX";
    struct diario_repasse_federacao_v1 antigo;
    struct dados_federacao dados;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = 1u;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_COLETA;
    antigo.estados_participantes = UINT32_C(0x3);
    antigo.tabelas[0][debt_index(1u, VACINA)] = 4u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    errno = 0;
    assert(carregar_diario_federacao(&dados, diretorio) == -1);
    assert(errno == ENOTSUP);
    terminar_fixture(diretorio, &dados);
}

static void testar_migracao_v5_e_etapas_persistidas(void)
{
    char diretorio[] = "/tmp/datasus-fed-v5-XXXXXX";
    struct diario_repasse_federacao_prefixo_persistido antigo;
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V5;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_COLETA;
    antigo.estados_participantes = UINT32_C(0x1);
    antigo.estados_coletados = UINT32_C(0x1);
    antigo.prazo_retorno_unix = (uint64_t)time(NULL) + 240u;
    antigo.proximo_ciclo = 702u;
    antigo.ciclo_atual = 701u;
    antigo.ultimo_ciclo_concluido = 700u;
    iniciar_fixture(diretorio, &dados, &antigo, sizeof(antigo));

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    assert(dados.repasse.versao == VERSAO_REPASSE_FEDERACAO);
    assert(dados.repasse.etapa_estados[0] == ETAPA_ESTADO_RELATORIO_RECEBIDO);
    assert(dados.repasse.estados_enviados == 0u);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.etapa_estados[0] ==
           ETAPA_ESTADO_RELATORIO_RECEBIDO);
    destruir_pilhas_repasse(&recarregado.repasse);
    terminar_fixture(diretorio, &dados);
}

static void testar_etapa_envio_e_confirmacao_independentes(void)
{
    char diretorio[] = "/tmp/datasus-fed-etapas-v7-XXXXXX";
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    assert(mkdtemp(diretorio) != NULL);
    memset(&dados, 0, sizeof(dados));
    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    dados.repasse.ativo = 1u;
    dados.repasse.fase = FASE_REPASSE_DISTRIBUICAO;
    dados.repasse.estados_participantes = UINT32_C(0x1);
    dados.repasse.estados_coletados = UINT32_C(0x1);
    dados.repasse.estados_enviados = UINT32_C(0x1);
    dados.repasse.estados_confirmados = 0u;
    dados.repasse.etapa_estados[0] = ETAPA_ESTADO_COMPENSACAO_ENVIADA;
    dados.repasse.prazo_retorno_unix = (uint64_t)time(NULL) + 240u;
    dados.repasse.proximo_ciclo = 802u;
    dados.repasse.ciclo_atual = 801u;
    dados.repasse.ultimo_ciclo_concluido = 800u;
    assert(salvar_diario_federacao(&dados) == 0);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.estados_enviados == UINT32_C(0x1));
    assert(recarregado.repasse.estados_confirmados == 0u);
    assert(recarregado.repasse.etapa_estados[0] ==
           ETAPA_ESTADO_COMPENSACAO_ENVIADA);
    assert(recarregado.repasse.estados[0].id_estado == 0u);
    assert(recarregado.repasse.estados[0].relatorio_recebido == 1u);
    assert(recarregado.repasse.estados[0].compensacao_enviada == 1u);
    assert(recarregado.repasse.estados[0].recebimento_confirmado == 0u);
    assert(recarregado.repasse.estados[0].ultima_etapa ==
           ETAPA_ESTADO_COMPENSACAO_ENVIADA);
    destruir_pilhas_repasse(&recarregado.repasse);

    dados.repasse.estados_confirmados = UINT32_C(0x1);
    dados.repasse.etapa_estados[0] = ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO;
    assert(salvar_diario_federacao(&dados) == 0);
    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.estados_confirmados == UINT32_C(0x1));
    assert(recarregado.repasse.etapa_estados[0] ==
           ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO);
    assert(recarregado.repasse.estados[0].recebimento_confirmado == 1u);
    assert(recarregado.repasse.estados[0].ultima_etapa ==
           ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO);
    destruir_pilhas_repasse(&recarregado.repasse);
    terminar_fixture(diretorio, &dados);
}

static void testar_consumo_prazo_e_persistencia_do_ciclo(void)
{
    char diretorio[] = "/tmp/datasus-fed-consumir-prazo-XXXXXX";
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    uint32_t participantes = UINT32_C(0x3);
    uint32_t coletados = UINT32_C(0x1);
    uint32_t pendente_inativo = UINT32_C(0x2);

    assert(mkdtemp(diretorio) != NULL);
    memset(&dados, 0, sizeof(dados));
    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    dados.repasse.ativo = 1u;
    dados.repasse.fase = FASE_REPASSE_COLETA;
    dados.repasse.estados_participantes = participantes;
    dados.repasse.estados_coletados = coletados;
    dados.repasse.estados_inativos = pendente_inativo;
    dados.repasse.etapa_estados[0] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
    assert(adicionar_divida_interestadual(&dados.repasse, 0u, 1u,
                                           CONSULTA, 12u) == 0);
    assert(adicionar_divida_municipal_recebida(&dados.repasse, 0u, 1u,
                                                10u, 12u, 0u) == 0);
    assert(datasus_debt_stack_add(&dados.repasse.debitos_municipais_agrupados,
                                  1u, 10u, CONSULTA, 12u) == 0);
    dados.repasse.estados[0].obrigacoes_municipais[CONSULTA] = 3u;
    dados.repasse.estados[0].cotas[CONSULTA] = 509u;
    dados.repasse.dividas_estaduais[debt_index(0u, CONSULTA)] = 12;
    dados.repasse.dividas_estaduais[debt_index(1u, CONSULTA)] = -12;
    dados.repasse.ciclo_atual = 501u;
    dados.repasse.proximo_ciclo = 502u;
    dados.repasse.prazo_retorno_unix = (uint64_t)time(NULL) - 1u;
    assert(salvar_diario_federacao(&dados) == 0);

    assert(consumir_prazo_retorno_se_pendentes_inativos(
               &dados, coletados) == 0);
    assert(dados.repasse.prazo_retorno_unix == 0u);
    assert(dados.repasse.ativo == 1u);
    assert(dados.repasse.estados_participantes == participantes);
    assert(dados.repasse.estados_coletados == coletados);
    assert(dados.repasse.estados_inativos == pendente_inativo);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.ativo == 1u);
    assert(recarregado.repasse.prazo_retorno_unix == 0u);
    assert(recarregado.repasse.estados_inativos == pendente_inativo);
    assert(recarregado.repasse.pilha_dividas_interestaduais.size == 1u);
    assert(recarregado.repasse.pilha_dividas_municipais_recebidas.size == 1u);
    assert(recarregado.repasse.debitos_municipais_agrupados.size == 1u);
    assert(recarregado.repasse.debitos_municipais_agrupados.items[0]
               .debtor_municipality_global == 10u);
    assert(recarregado.repasse.estados[0].obrigacoes_municipais[CONSULTA] == 3u);
    assert(recarregado.repasse.estados[0].cotas[CONSULTA] == 509u);
    assert(recarregado.repasse.dividas_estaduais[debt_index(0u, CONSULTA)] == 12);
    assert(recarregado.repasse.dividas_estaduais[debt_index(1u, CONSULTA)] == -12);

    /* O retorno limpa a inatividade sem recriar o prazo vencido. */
    assert(atualizar_estado_indisponivel(&recarregado, 1u, 1) == 0);
    assert(recarregado.repasse.prazo_retorno_unix == 0u);
    assert((recarregado.repasse.estados_inativos & pendente_inativo) == 0u);
    /* Se cair novamente antes de concluir o ciclo, não ganha outro prazo. */
    assert(atualizar_estado_indisponivel(&recarregado, 1u, 0) == 0);
    assert((recarregado.repasse.estados_inativos & pendente_inativo) != 0u);

    destruir_pilhas_repasse(&recarregado.repasse);
    destruir_pilhas_repasse(&dados.repasse);
    assert(unlink(dados.caminho_repasse) == 0);
    {
        char subdiretorio[PATH_MAX];
        assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/federacao",
                        diretorio) > 0);
        assert(rmdir(subdiretorio) == 0);
    }
    assert(rmdir(diretorio) == 0);
}


static void testar_migracao_v6_com_vetor_controle(void)
{
    char diretorio[] = "/tmp/datasus-fed-v6-XXXXXX";
    struct diario_repasse_federacao_prefixo_persistido antigo;
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    uint32_t enviados = UINT32_C(0x1);
    uint32_t etapas[MAX_STATES] = {0};
    uint8_t *buffer;
    size_t total;
    assert(mkdtemp(diretorio) != NULL);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_REPASSE_FEDERACAO;
    antigo.versao = VERSAO_REPASSE_FEDERACAO_V6;
    antigo.ativo = 1u;
    antigo.fase = FASE_REPASSE_DISTRIBUICAO;
    antigo.estados_participantes = UINT32_C(0x1);
    antigo.estados_coletados = UINT32_C(0x1);
    antigo.prazo_retorno_unix = (uint64_t)time(NULL) + 240u;
    antigo.proximo_ciclo = 752u;
    antigo.ciclo_atual = 751u;
    antigo.ultimo_ciclo_concluido = 750u;
    antigo.estados[0].cotas[CONSULTA] = 500u;
    antigo.dividas_estaduais[debt_index(0u, CONSULTA)] = 0;
    etapas[0] = ETAPA_ESTADO_COMPENSACAO_ENVIADA;
    total = sizeof(antigo) + sizeof(enviados) + sizeof(etapas);
    buffer = calloc(1u, total);
    assert(buffer != NULL);
    memcpy(buffer, &antigo, sizeof(antigo));
    memcpy(buffer + sizeof(antigo), &enviados, sizeof(enviados));
    memcpy(buffer + sizeof(antigo) + sizeof(enviados), etapas,
           sizeof(etapas));
    iniciar_fixture(diretorio, &dados, buffer, total);
    free(buffer);

    assert(carregar_diario_federacao(&dados, diretorio) == 0);
    assert(dados.repasse.versao == VERSAO_REPASSE_FEDERACAO);
    assert(dados.repasse.estados[0].id_estado == 0u);
    assert(dados.repasse.estados[0].relatorio_recebido == 1u);
    assert(dados.repasse.estados[0].compensacao_enviada == 1u);
    assert(dados.repasse.estados[0].recebimento_confirmado == 0u);
    assert(dados.repasse.estados[0].ultima_etapa ==
           ETAPA_ESTADO_COMPENSACAO_ENVIADA);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert(recarregado.repasse.estados[0].compensacao_enviada == 1u);
    assert(recarregado.repasse.estados[0].recebimento_confirmado == 0u);
    destruir_pilhas_repasse(&recarregado.repasse);
    terminar_fixture(diretorio, &dados);
}

static void testar_vetor_estadual_liquido_considera_obrigacoes_municipais(void)
{
    struct diario_repasse_federacao repasse;
    memset(&repasse, 0, sizeof(repasse));
    repasse.marca = MARCA_REPASSE_FEDERACAO;
    repasse.versao = VERSAO_REPASSE_FEDERACAO;
    repasse.ativo = 1u;
    repasse.fase = FASE_REPASSE_COLETA;
    repasse.estados_participantes = UINT32_C(0x3);
    repasse.estados_coletados = UINT32_C(0x3);
    repasse.etapa_estados[0] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
    repasse.etapa_estados[1] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
    repasse.estados[0].obrigacoes_municipais[CONSULTA] = 5u;
    repasse.estados[1].obrigacoes_municipais[CONSULTA] = 3u;
    assert(adicionar_divida_interestadual(&repasse, 0u, 1u,
                                           CONSULTA, 10u) == 0);
    assert(adicionar_divida_municipal_recebida(&repasse, 0u, 1u,
                                                10u, 10u, 0u) == 0);
    sincronizar_vetor_controle_estado(&repasse);

    assert(calcular_alocacoes_completas(&repasse, UINT32_C(0x3)) == 0);
    repasse.fase = FASE_REPASSE_DISTRIBUICAO;
    sincronizar_vetor_controle_estado(&repasse);
    assert(repasse.estados[0].cotas[CONSULTA] == 505u);
    assert(repasse.estados[1].cotas[CONSULTA] == 487u);
    assert(repasse.estados[0].deficit_estadual[CONSULTA] == 0u);
    assert(repasse.estados[1].deficit_estadual[CONSULTA] == 0u);
    assert(repasse.dividas_estaduais[debt_index(0u, CONSULTA)] == 5);
    assert(repasse.dividas_estaduais[debt_index(1u, CONSULTA)] == -13);
    assert(validar_diario_repasse(&repasse) == 0);
    destruir_pilhas_repasse(&repasse);
}

static void testar_deficit_estadual_e_estoque_zero(void)
{
    struct diario_repasse_federacao repasse;
    memset(&repasse, 0, sizeof(repasse));
    repasse.marca = MARCA_REPASSE_FEDERACAO;
    repasse.versao = VERSAO_REPASSE_FEDERACAO;
    repasse.ativo = 1u;
    repasse.fase = FASE_REPASSE_COLETA;
    repasse.estados_participantes = UINT32_C(0x1);
    repasse.estados_coletados = UINT32_C(0x1);
    repasse.etapa_estados[0] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
    repasse.estados[0].obrigacoes_municipais[CONSULTA] = 700u;
    repasse.estados[0].obrigacoes_municipais[VACINA] = 120u;
    sincronizar_vetor_controle_estado(&repasse);

    assert(calcular_alocacoes_completas(&repasse, UINT32_C(0x1)) == 0);
    repasse.fase = FASE_REPASSE_DISTRIBUICAO;
    sincronizar_vetor_controle_estado(&repasse);
    assert(repasse.estados[0].cotas[CONSULTA] == 0u);
    assert(repasse.estados[0].deficit_estadual[CONSULTA] == 200u);
    assert(repasse.estados[0].cotas[VACINA] == 380u);
    assert(repasse.estados[0].deficit_estadual[VACINA] == 0u);
    assert(repasse.dividas_estaduais[debt_index(0u, CONSULTA)] == -700);
    assert(repasse.dividas_estaduais[debt_index(0u, VACINA)] == -120);
    assert(validar_diario_repasse(&repasse) == 0);
    destruir_pilhas_repasse(&repasse);
}

static void testar_deadline_inatividade_e_retorno(void)
{
    char diretorio[] = "/tmp/datasus-fed-deadline-XXXXXX";
    struct dados_federacao dados;
    struct dados_federacao recarregado;
    uint32_t bit_estado_1 = UINT32_C(1) << 1u;
    assert(mkdtemp(diretorio) != NULL);
    memset(&dados, 0, sizeof(dados));
    assert(carregar_diario_federacao(&dados, diretorio) == 0);

    dados.repasse.ativo = 1u;
    dados.repasse.fase = FASE_REPASSE_COLETA;
    dados.repasse.estados_participantes = bit_estado_1;
    dados.repasse.ciclo_atual = 401u;
    dados.repasse.proximo_ciclo = 402u;
    dados.repasse.prazo_retorno_unix = (uint64_t)time(NULL) - 1u;
    assert(salvar_diario_federacao(&dados) == 0);

    assert(atualizar_estado_indisponivel(&dados, 1u, 0) == 0);
    assert((dados.repasse.estados_inativos & bit_estado_1) != 0u);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_diario_federacao(&recarregado, diretorio) == 0);
    assert((recarregado.repasse.estados_inativos & bit_estado_1) != 0u);
    assert(recarregado.repasse.prazo_retorno_unix ==
           dados.repasse.prazo_retorno_unix);

    assert(atualizar_estado_indisponivel(&recarregado, 1u, 1) == 0);
    assert((recarregado.repasse.estados_inativos & bit_estado_1) == 0u);

    terminar_fixture(diretorio, &dados);
}

int main(void)
{
    testar_migracao_v4();
    testar_migracao_v3();
    testar_migracao_v2();
    testar_migracao_v1();
    testar_rejeicao_v2_com_divida_sem_detalhe_municipal();
    testar_rejeicao_v1_com_divida_sem_detalhe_municipal();
    testar_migracao_v5_e_etapas_persistidas();
    testar_migracao_v6_com_vetor_controle();
    testar_etapa_envio_e_confirmacao_independentes();
    testar_vetor_estadual_liquido_considera_obrigacoes_municipais();
    testar_deficit_estadual_e_estoque_zero();
    testar_deadline_inatividade_e_retorno();
    testar_consumo_prazo_e_persistencia_do_ciclo();
    puts("test_federation_migrations: OK (snapshots v1-v6 migrados quando preservam dados; vetor de controle por Estado, pilhas, vetor 64, saldo líquido com obrigações e déficit estadual)");
    return 0;
}
