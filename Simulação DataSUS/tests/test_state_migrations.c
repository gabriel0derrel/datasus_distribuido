#define _POSIX_C_SOURCE 200809L
#define main datasus_estado_program_main
#include "../estado/estado.c"
#undef main

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void preparar_diretorio(char diretorio[])
{
    assert(mkdtemp(diretorio) != NULL);
}

static void preparar_compensacoes(struct compensacoes_municipais *comp)
{
    memset(comp, 0, sizeof(*comp));
    comp->marca = MARCA_COMPENSACOES;
    comp->versao = VERSAO_COMPENSACOES;
    comp->dividas_intraestaduais[0 * SERVICE_COUNT + CONSULTA] = -7;
    comp->dividas_intraestaduais[2 * SERVICE_COUNT + VACINA] = 9;
    comp->creditos_interestaduais[3][CONSULTA] = 11;
}

static void preparar_compensacoes_legado(
    struct compensacoes_municipais_legado *comp)
{
    memset(comp, 0, sizeof(*comp));
    comp->marca = MARCA_COMPENSACOES;
    comp->versao = VERSAO_COMPENSACOES;
    comp->saldo_interno[0][CONSULTA] = -7;
    comp->saldo_interno[2][VACINA] = 9;
    comp->credito_externo[3][CONSULTA] = 11u;
}

static void verificar_recarregamento(const char *diretorio,
                                     uint8_t estado_id,
                                     int32_t divida_esperada,
                                     uint64_t sequencia_esperada,
                                     uint64_t ciclo_esperado,
                                     uint32_t corte_ativo_esperado,
                                     uint16_t mascara_enviada_esperada,
                                     uint16_t mascara_confirmada_esperada)
{
    struct dados_estado recarregado;
    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_dados_estado(&recarregado, diretorio, estado_id) == 0);
    assert(recarregado.dividas[debt_index(2u, CONSULTA)] == divida_esperada);
    assert(recarregado.ultima_sequencia[4] == sequencia_esperada);
    assert(recarregado.ultimo_ciclo_concluido == ciclo_esperado);
    assert(recarregado.corte.ativo == corte_ativo_esperado);
    assert(recarregado.corte.municipios_enviados ==
           mascara_enviada_esperada);
    assert(recarregado.corte.municipios_confirmados ==
           mascara_confirmada_esperada);
    assert(recarregado.compensacoes.dividas_intraestaduais[0 * SERVICE_COUNT + CONSULTA] == -7);
    assert(recarregado.compensacoes.dividas_intraestaduais[2 * SERVICE_COUNT + VACINA] == 9);
    assert(recarregado.compensacoes.creditos_interestaduais[3][CONSULTA] == 11u);
}

static void limpar_diretorio(const char *diretorio, uint8_t estado_id)
{
    char arquivo[PATH_MAX];
    char subdiretorio[PATH_MAX];
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_%u",
                    diretorio, (unsigned int)estado_id) > 0);
    assert(snprintf(arquivo, sizeof(arquivo), "%s/estado_persistente.bin",
                    subdiretorio) > 0);
    assert(unlink(arquivo) == 0);
    assert(rmdir(subdiretorio) == 0);
    assert(rmdir(diretorio) == 0);
}


static void testar_migracao_v4(void)
{
    char diretorio[] = "/tmp/datasus-state-v4-XXXXXX";
    char subdiretorio[PATH_MAX];
    char arquivo[PATH_MAX];
    struct estado_persistido_v4 antigo;
    struct dados_estado dados;
    struct dados_estado recarregado;

    preparar_diretorio(diretorio);
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_11",
                    diretorio) > 0);
    assert(ensure_directory(subdiretorio) == 0);
    assert(snprintf(arquivo, sizeof(arquivo), "%s/estado_persistente.bin",
                    subdiretorio) > 0);

    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_ESTADO;
    antigo.versao = VERSAO_ESTADO_V4;
    antigo.dividas[debt_index(2u, CONSULTA)] = 321;
    antigo.dividas_municipais[40u][CONSULTA] = 6u;
    antigo.corte.dividas_municipais[20u][VACINA] = 4u;
    preparar_compensacoes_legado(&antigo.compensacoes);
    preparar_compensacoes_legado(&antigo.corte.compensacoes);
    antigo.ultima_sequencia[4] = 111u;
    antigo.ultimo_ciclo_concluido = 89u;
    antigo.corte.ativo = 1u;
    antigo.corte.plano_pronto = 1u;
    antigo.corte.municipios_enviados = UINT16_C(0x3);
    antigo.corte.municipios_confirmados = UINT16_C(0x1);
    antigo.corte.id_ciclo = 90u;
    antigo.corte.totais[CONSULTA] = 500u;
    antigo.corte.cotas[0][CONSULTA] = 48u;
    antigo.corte.novas_obrigacoes[0][CONSULTA] = 2u;
    antigo.corte.obrigacoes_municipais[0][CONSULTA] = 3u;
    assert(save_file_atomic(arquivo, &antigo, sizeof(antigo)) == 0);

    memset(&dados, 0, sizeof(dados));
    assert(carregar_dados_estado(&dados, diretorio, 11u) == 0);
    assert(dados.corte.ativo == 1u);
    assert(dados.corte.plano_pronto == 1u);
    assert(dados.corte.id_ciclo == 90u);
    assert(dados.corte.municipios_enviados == UINT16_C(0x3));
    assert(dados.corte.municipios_confirmados == UINT16_C(0x1));
    assert(dados.corte.novas_obrigacoes[0][CONSULTA] == 2u);
    assert(dados.corte.obrigacoes_municipais[0][CONSULTA] == 3u);
    assert(dados.dividas_municipais.size == 1u);
    assert(dados.dividas_municipais.items[0].debtor_state == 4u);
    assert(dados.dividas_municipais.items[0].debtor_municipality_global == 40u);
    assert(dados.dividas_municipais.items[0].quantity[CONSULTA] == 6u);
    assert(dados.corte.dividas_municipais.size == 1u);
    assert(dados.corte.dividas_municipais.items[0].debtor_municipality_global == 20u);
    assert(dados.corte.dividas_municipais.items[0].quantity[VACINA] == 4u);

    memset(&recarregado, 0, sizeof(recarregado));
    assert(carregar_dados_estado(&recarregado, diretorio, 11u) == 0);
    assert(recarregado.corte.id_ciclo == 90u);
    assert(recarregado.corte.novas_obrigacoes[0][CONSULTA] == 2u);
    assert(recarregado.dividas[debt_index(2u, CONSULTA)] == 321);
    assert(recarregado.dividas_municipais.size == 1u);
    assert(recarregado.dividas_municipais.items[0].quantity[CONSULTA] == 6u);
    assert(recarregado.corte.dividas_municipais.size == 1u);
    assert(recarregado.corte.dividas_municipais.items[0].quantity[VACINA] == 4u);
    datasus_debt_stack_destroy(&dados.dividas_municipais);
    datasus_debt_stack_destroy(&dados.corte.dividas_municipais);
    datasus_debt_stack_destroy(&recarregado.dividas_municipais);
    datasus_debt_stack_destroy(&recarregado.corte.dividas_municipais);

    limpar_diretorio(diretorio, 11u);
}

static void testar_migracao_v3(void)
{
    char diretorio[] = "/tmp/datasus-state-v3-XXXXXX";
    struct dados_estado dados;
    struct estado_persistido_v3 antigo;

    preparar_diretorio(diretorio);
    memset(&dados, 0, sizeof(dados));
    assert(snprintf(dados.caminho_estado, sizeof(dados.caminho_estado),
                    "%s/estado_7/estado_persistente.bin", diretorio) > 0);
    {
        char subdiretorio[PATH_MAX];
        assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_7",
                        diretorio) > 0);
        assert(ensure_directory(subdiretorio) == 0);
    }

    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_ESTADO;
    antigo.versao = VERSAO_ESTADO_V3;
    antigo.dividas[debt_index(2u, CONSULTA)] = 321;
    preparar_compensacoes_legado(&antigo.compensacoes);
    preparar_compensacoes_legado(&antigo.corte.compensacoes);
    antigo.ultima_sequencia[4] = 88u;
    antigo.ultimo_ciclo_concluido = 70u;
    antigo.corte.ativo = 1u;
    antigo.corte.plano_pronto = 1u;
    antigo.corte.municipios_confirmados = UINT32_C(0x5);
    antigo.corte.id_ciclo = 71u;
    antigo.corte.dividas[debt_index(3u, VACINA)] = 42;
    antigo.corte.compensacoes = antigo.compensacoes;
    antigo.corte.totais[CONSULTA] = 500u;
    antigo.corte.cotas[0][CONSULTA] = 57u;
    assert(save_file_atomic(dados.caminho_estado, &antigo,
                            sizeof(antigo)) == 0);

    memset(&dados, 0, sizeof(dados));
    assert(carregar_dados_estado(&dados, diretorio, 7u) == 0);
    assert(dados.corte.id_ciclo == 71u);
    assert(dados.corte.dividas[debt_index(3u, VACINA)] == 42);
    assert(dados.corte.municipios_enviados == UINT16_C(0x5));
    assert(dados.corte.municipios_confirmados == UINT16_C(0x5));
    verificar_recarregamento(diretorio, 7u, 321, 88u, 70u, 1u,
                             UINT16_C(0x5), UINT16_C(0x5));
    limpar_diretorio(diretorio, 7u);
}

static void testar_migracao_v2(void)
{
    char diretorio[] = "/tmp/datasus-state-v2-XXXXXX";
    char subdiretorio[PATH_MAX];
    char arquivo[PATH_MAX];
    struct estado_persistido_v2 antigo;
    struct dados_estado dados;

    preparar_diretorio(diretorio);
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_8",
                    diretorio) > 0);
    assert(ensure_directory(subdiretorio) == 0);
    assert(snprintf(arquivo, sizeof(arquivo), "%s/estado_persistente.bin",
                    subdiretorio) > 0);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_ESTADO;
    antigo.versao = VERSAO_ESTADO_ANTERIOR;
    antigo.dividas[debt_index(2u, CONSULTA)] = 255u;
    preparar_compensacoes_legado(&antigo.compensacoes);
    preparar_compensacoes_legado(&antigo.corte.compensacoes);
    antigo.ultima_sequencia[4] = 99u;
    antigo.ultimo_ciclo_concluido = 80u;
    antigo.corte.ativo = 0u;
    antigo.corte.plano_pronto = 0u;
    antigo.corte.dividas[debt_index(1u, VACINA)] = 13u;
    assert(save_file_atomic(arquivo, &antigo, sizeof(antigo)) == 0);

    memset(&dados, 0, sizeof(dados));
    assert(carregar_dados_estado(&dados, diretorio, 8u) == 0);
    assert(dados.dividas[debt_index(2u, CONSULTA)] == 255);
    assert(dados.corte.dividas[debt_index(1u, VACINA)] == 13);
    verificar_recarregamento(diretorio, 8u, 255, 99u, 80u, 0u, 0u, 0u);
    limpar_diretorio(diretorio, 8u);
}

static void testar_migracao_v1(void)
{
    char diretorio[] = "/tmp/datasus-state-v1-XXXXXX";
    char subdiretorio[PATH_MAX];
    char arquivo[PATH_MAX];
    struct estado_persistido_v1 antigo;
    struct dados_estado dados;

    preparar_diretorio(diretorio);
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_9",
                    diretorio) > 0);
    assert(ensure_directory(subdiretorio) == 0);
    assert(snprintf(arquivo, sizeof(arquivo), "%s/estado_persistente.bin",
                    subdiretorio) > 0);
    memset(&antigo, 0, sizeof(antigo));
    antigo.marca = MARCA_ESTADO;
    antigo.versao = VERSAO_ESTADO_V1;
    antigo.dividas[debt_index(2u, CONSULTA)] = 17u;
    preparar_compensacoes_legado(&antigo.compensacoes);
    antigo.ultima_sequencia[4] = 12u;
    assert(save_file_atomic(arquivo, &antigo, sizeof(antigo)) == 0);

    memset(&dados, 0, sizeof(dados));
    assert(carregar_dados_estado(&dados, diretorio, 9u) == 0);
    assert(dados.dividas[debt_index(2u, CONSULTA)] == 17);
    assert(dados.ultimo_ciclo_concluido == 0u);
    assert(dados.corte.ativo == 0u);
    verificar_recarregamento(diretorio, 9u, 17, 12u, 0u, 0u, 0u, 0u);
    limpar_diretorio(diretorio, 9u);
}

static void testar_migracao_arquivos_legados(void)
{
    char diretorio[] = "/tmp/datasus-state-legacy-XXXXXX";
    char subdiretorio[PATH_MAX];
    char arquivo_dividas[PATH_MAX];
    char arquivo_compensacoes[PATH_MAX];
    uint8_t dividas_antigas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes_antigas;
    struct dados_estado dados;

    preparar_diretorio(diretorio);
    assert(snprintf(subdiretorio, sizeof(subdiretorio), "%s/estado_10",
                    diretorio) > 0);
    assert(ensure_directory(subdiretorio) == 0);
    assert(snprintf(arquivo_dividas, sizeof(arquivo_dividas),
                    "%s/dividas_interestaduais.bin", subdiretorio) > 0);
    assert(snprintf(arquivo_compensacoes, sizeof(arquivo_compensacoes),
                    "%s/compensacoes_municipais.bin", subdiretorio) > 0);
    memset(dividas_antigas, 0, sizeof(dividas_antigas));
    dividas_antigas[debt_index(2u, CONSULTA)] = 42u;
    preparar_compensacoes_legado(&compensacoes_antigas);
    assert(save_file_atomic(arquivo_dividas, dividas_antigas,
                            sizeof(dividas_antigas)) == 0);
    assert(save_file_atomic(arquivo_compensacoes, &compensacoes_antigas,
                            sizeof(compensacoes_antigas)) == 0);

    memset(&dados, 0, sizeof(dados));
    assert(carregar_dados_estado(&dados, diretorio, 10u) == 0);
    assert(dados.dividas[debt_index(2u, CONSULTA)] == 42);
    verificar_recarregamento(diretorio, 10u, 42, 0u, 0u, 0u, 0u, 0u);

    assert(snprintf(arquivo_dividas, sizeof(arquivo_dividas),
                    "%s/estado_persistente.bin", subdiretorio) > 0);
    assert(unlink(arquivo_dividas) == 0);
    assert(snprintf(arquivo_dividas, sizeof(arquivo_dividas),
                    "%s/dividas_interestaduais.bin", subdiretorio) > 0);
    assert(unlink(arquivo_dividas) == 0);
    assert(unlink(arquivo_compensacoes) == 0);
    assert(rmdir(subdiretorio) == 0);
    assert(rmdir(diretorio) == 0);
}

int main(void)
{
    testar_migracao_v4();
    testar_migracao_v3();
    testar_migracao_v2();
    testar_migracao_v1();
    testar_migracao_arquivos_legados();
    puts("test_state_migrations: OK (snapshots v1/v2/v3/v4 e arquivos legados migrados e recarregados)");
    return 0;
}
