#define main datasus_federacao_programa_main
#include "../federacao/federacao.c"
#undef main

#include <string.h>
#include <time.h>

/* Fixture de integração: ciclo persistente com Estado 0 já coletado e
 * Estado 1 inativo, aguardando novo registro após prazo vencido. */
int main(int argc, char **argv)
{
    struct dados_federacao dados;

    if (argc != 2)
        return 2;
    memset(&dados, 0, sizeof(dados));
    if (carregar_diario_federacao(&dados, argv[1]) < 0)
        return 3;
    dados.repasse.ativo = 1u;
    dados.repasse.fase = FASE_REPASSE_COLETA;
    dados.repasse.estados_participantes = UINT32_C(0x3);
    dados.repasse.estados_coletados = UINT32_C(0x1);
    dados.repasse.estados_confirmados = 0u;
    dados.repasse.etapa_estados[0] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
    dados.repasse.estados_inativos = UINT32_C(0x2);
    dados.repasse.prazo_retorno_unix = (uint64_t)time(NULL) - 1u;
    dados.repasse.proximo_ciclo = 102u;
    dados.repasse.ciclo_atual = 101u;
    dados.repasse.ultimo_ciclo_concluido = 100u;
    return salvar_diario_federacao(&dados) == 0 ? 0 : 4;
}
