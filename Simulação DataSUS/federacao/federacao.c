#include "model.h"
#include "network.h"
#include "protocol.h"
#include "persistence.h"
#include "domain.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define PORTA_FEDERACAO_PADRAO 1701u
#define INTERVALO_MENSAL_SEGUNDOS (5u * 60u)
#define TAMANHO_ENDERECO 256u
#define TEMPO_ESPERA_REDE 240
#define MARCA_REPASSE_FEDERACAO UINT32_C(0x46454432)
#define VERSAO_REPASSE_FEDERACAO 7u
#define VERSAO_REPASSE_FEDERACAO_V6 6u
#define VERSAO_REPASSE_FEDERACAO_V5 5u
#define VERSAO_REPASSE_FEDERACAO_V4 4u
#define VERSAO_REPASSE_FEDERACAO_V3 3u
#define VERSAO_REPASSE_FEDERACAO_V2 2u
#define PRAZO_RETORNO_ESTADO_SEGUNDOS 240u
#define FASE_REPASSE_COLETA 1u
#define FASE_REPASSE_DISTRIBUICAO 2u
#define ETAPA_ESTADO_NENHUMA 0u
#define ETAPA_ESTADO_RELATORIO_RECEBIDO 1u
#define ETAPA_ESTADO_COMPENSACAO_ENVIADA 2u
#define ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO 3u

struct estado_conectado {
    char endereco[TAMANHO_ENDERECO];
    uint16_t porta;
    int cadastrado;
    int descritor;
};

struct registro_divida_interestadual {
    uint8_t estado_credor;
    uint8_t estado_devedor;
    uint8_t servico;
    uint8_t reservado;
    uint32_t quantidade;
};

struct pilha_dividas_interestaduais {
    struct registro_divida_interestadual *items;
    size_t size;
    size_t capacity;
};

struct registro_divida_municipal_recebida {
    uint8_t estado_credor;
    uint8_t estado_devedor;
    uint16_t municipio_global_devedor;
    uint32_t quantidade[SERVICE_COUNT];
};

struct pilha_dividas_municipais_recebidas {
    struct registro_divida_municipal_recebida *items;
    size_t size;
    size_t capacity;
};

struct controle_estado_repasse {
    /* Registro explícito do vetor de controle da Federação (§2.1.5). */
    uint32_t id_estado;
    uint32_t relatorio_recebido;
    uint32_t compensacao_enviada;
    uint32_t recebimento_confirmado;
    uint32_t ultima_etapa;
    uint32_t obrigacoes_municipais[SERVICE_COUNT];
    uint32_t cotas[SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
};

/* Layout de alocação do diário v6, conservado para migração binária. */
struct controle_estado_repasse_v6 {
    uint32_t obrigacoes_municipais[SERVICE_COUNT];
    uint32_t cotas[SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
};

struct controle_estado_repasse_status_persistido {
    uint32_t id_estado;
    uint32_t relatorio_recebido;
    uint32_t compensacao_enviada;
    uint32_t recebimento_confirmado;
    uint32_t ultima_etapa;
};

struct diario_repasse_federacao {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t estados_inativos;
    uint32_t estados_enviados;
    /* Última etapa persistida individualmente para cada Estado participante. */
    uint32_t etapa_estados[MAX_STATES];
    uint64_t prazo_retorno_unix;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    /* Único vetor fixo de saldos de dívidas estaduais da Federação (§2.1.2). */
    int32_t dividas_estaduais[DEBT_TABLE_SIZE];
    struct controle_estado_repasse estados[MAX_STATES];
    /* Coleções de tamanho variável são pilhas independentes (§2.1.3/2.1.4). */
    struct pilha_dividas_interestaduais pilha_dividas_interestaduais;
    struct pilha_dividas_municipais_recebidas pilha_dividas_municipais_recebidas;
    struct datasus_municipal_debt_stack debitos_municipais_agrupados;
};

struct diario_repasse_federacao_prefixo_persistido {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t estados_inativos;
    uint64_t prazo_retorno_unix;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    int32_t dividas_estaduais[DEBT_TABLE_SIZE];
    struct controle_estado_repasse_v6 estados[MAX_STATES];
    uint32_t quantidade_dividas_interestaduais;
    uint32_t quantidade_dividas_municipais_recebidas;
    uint32_t quantidade_debitos_municipais_agrupados;
};

/* Layout v4 anterior: matrizes fixas mantidas apenas para migração. */
struct diario_repasse_federacao_v4 {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t estados_inativos;
    uint64_t prazo_retorno_unix;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    int32_t tabelas[MAX_STATES][DEBT_TABLE_SIZE];
    uint32_t obrigacoes_municipais[MAX_STATES][SERVICE_COUNT];
    uint32_t dividas_municipais[MAX_STATES][MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t cotas[MAX_STATES][SERVICE_COUNT];
    uint32_t deficit_estadual[MAX_STATES][SERVICE_COUNT];
    uint32_t debitos_municipais[MAX_STATES][MAX_MUNICIPALITIES][SERVICE_COUNT];
};

struct diario_repasse_federacao_v3 {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t reservado;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    int32_t tabelas[MAX_STATES][DEBT_TABLE_SIZE];
    uint32_t obrigacoes_municipais[MAX_STATES][SERVICE_COUNT];
    uint32_t dividas_municipais[MAX_STATES][MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t cotas[MAX_STATES][SERVICE_COUNT];
    uint32_t deficit_estadual[MAX_STATES][SERVICE_COUNT];
    uint32_t debitos_municipais[MAX_STATES][MAX_MUNICIPALITIES][SERVICE_COUNT];
};

struct diario_repasse_federacao_v2 {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t reservado;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    int32_t tabelas[MAX_STATES][DEBT_TABLE_SIZE];
    uint32_t cotas[MAX_STATES][SERVICE_COUNT];
};

struct diario_repasse_federacao_v1 {
    uint32_t marca;
    uint32_t versao;
    uint32_t ativo;
    uint32_t fase;
    uint32_t estados_participantes;
    uint32_t estados_coletados;
    uint32_t estados_confirmados;
    uint32_t reservado;
    uint64_t proximo_ciclo;
    uint64_t ciclo_atual;
    uint64_t ultimo_ciclo_concluido;
    uint8_t tabelas[MAX_STATES][DEBT_TABLE_SIZE];
    uint32_t cotas[MAX_STATES][SERVICE_COUNT];
};

struct dados_federacao {
    struct diario_repasse_federacao repasse;
    char caminho_repasse[PATH_MAX];
};

static volatile sig_atomic_t continuar_executando = 1;

static void sinalizar_encerramento(int sinal)
{
    (void)sinal;
    continuar_executando = 0;
}

/* Gancho opt-in para os ensaios de interrupção do diário da Federação. */
static void pausa_teste_federacao(const char *variavel,
                                  unsigned int progresso)
{
    const char *texto = getenv(variavel);
    char *fim = NULL;
    unsigned long alvo;
    if (texto == NULL || texto[0] == '\0')
        return;
    errno = 0;
    alvo = strtoul(texto, &fim, 10);
    if (errno != 0 || fim == texto || *fim != '\0' || alvo != progresso)
        return;
    fprintf(stderr, "Ponto de pausa de teste atingido: %s=%u.\n",
            variavel, progresso);
    fflush(stderr);
    (void)sleep(20u);
}

static int converter_uint(const char *texto, unsigned long maximo,
                          unsigned long *valor)
{
    char *fim;
    unsigned long convertido;

    errno = 0;
    convertido = strtoul(texto, &fim, 10);
    if (errno != 0 || texto[0] == '\0' || *fim != '\0' ||
        convertido > maximo)
        return -1;
    *valor = convertido;
    return 0;
}

static void uso(const char *programa)
{
    fprintf(stderr,
            "Uso: %s [--bind ENDERECO] [--port PORTA] "
            "[--interval-seconds SEGUNDOS]\n"
            "--data-dir DIRETORIO   persistência do ciclo de repasse (padrão: data)\n"
            "Use --interval-seconds 0 para fazer repasses apenas ao digitar "
            "\"settle\".\n", programa);
}

#define MAX_REGISTROS_DIVIDA_INTERESTADUAL \
    (MAX_STATES * (MAX_STATES - 1u) * SERVICE_COUNT)
#define MAX_REGISTROS_DIVIDA_MUNICIPAL \
    (MAX_STATES * (MAX_STATES - 1u) * MUNICIPALITIES_PER_STATE)

static void destruir_pilhas_repasse(struct diario_repasse_federacao *repasse)
{
    free(repasse->pilha_dividas_interestaduais.items);
    free(repasse->pilha_dividas_municipais_recebidas.items);
    repasse->pilha_dividas_interestaduais.items = NULL;
    repasse->pilha_dividas_interestaduais.size = 0u;
    repasse->pilha_dividas_interestaduais.capacity = 0u;
    repasse->pilha_dividas_municipais_recebidas.items = NULL;
    repasse->pilha_dividas_municipais_recebidas.size = 0u;
    repasse->pilha_dividas_municipais_recebidas.capacity = 0u;
    datasus_debt_stack_destroy(&repasse->debitos_municipais_agrupados);
}

static int clonar_pilhas_repasse(
    struct diario_repasse_federacao *destino,
    const struct diario_repasse_federacao *origem)
{
    memset(&destino->pilha_dividas_interestaduais, 0,
           sizeof(destino->pilha_dividas_interestaduais));
    memset(&destino->pilha_dividas_municipais_recebidas, 0,
           sizeof(destino->pilha_dividas_municipais_recebidas));
    datasus_debt_stack_init(&destino->debitos_municipais_agrupados);
    if (origem->pilha_dividas_interestaduais.size != 0u) {
        size_t bytes = origem->pilha_dividas_interestaduais.size *
                       sizeof(*origem->pilha_dividas_interestaduais.items);
        destino->pilha_dividas_interestaduais.items = malloc(bytes);
        if (destino->pilha_dividas_interestaduais.items == NULL)
            goto falha;
        memcpy(destino->pilha_dividas_interestaduais.items,
               origem->pilha_dividas_interestaduais.items, bytes);
        destino->pilha_dividas_interestaduais.size =
            destino->pilha_dividas_interestaduais.capacity =
                origem->pilha_dividas_interestaduais.size;
    }
    if (origem->pilha_dividas_municipais_recebidas.size != 0u) {
        size_t bytes = origem->pilha_dividas_municipais_recebidas.size *
                       sizeof(*origem->pilha_dividas_municipais_recebidas.items);
        destino->pilha_dividas_municipais_recebidas.items = malloc(bytes);
        if (destino->pilha_dividas_municipais_recebidas.items == NULL)
            goto falha;
        memcpy(destino->pilha_dividas_municipais_recebidas.items,
               origem->pilha_dividas_municipais_recebidas.items, bytes);
        destino->pilha_dividas_municipais_recebidas.size =
            destino->pilha_dividas_municipais_recebidas.capacity =
                origem->pilha_dividas_municipais_recebidas.size;
    }
    if (datasus_debt_stack_clone(&destino->debitos_municipais_agrupados,
                                  &origem->debitos_municipais_agrupados) < 0)
        goto falha;
    return 0;

falha:
    destruir_pilhas_repasse(destino);
    return -1;
}

static int adicionar_divida_interestadual(
    struct diario_repasse_federacao *repasse, uint8_t credor,
    uint8_t devedor, enum servico servico, uint32_t quantidade)
{
    struct pilha_dividas_interestaduais *pilha =
        &repasse->pilha_dividas_interestaduais;
    struct registro_divida_interestadual *itens;
    size_t i;
    int64_t saldo;
    size_t pos_credor;
    size_t pos_devedor;

    if (credor >= MAX_STATES || devedor >= MAX_STATES || credor == devedor ||
        (unsigned int)servico >= SERVICE_COUNT || quantidade == 0u ||
        pilha->size >= MAX_REGISTROS_DIVIDA_INTERESTADUAL) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0u; i < pilha->size; ++i) {
        const struct registro_divida_interestadual *existente =
            &pilha->items[i];
        if (existente->estado_credor == credor &&
            existente->estado_devedor == devedor &&
            existente->servico == (uint8_t)servico) {
            errno = EEXIST;
            return -1;
        }
    }
    if (pilha->size == pilha->capacity) {
        size_t capacidade = pilha->capacity == 0u ? 16u : pilha->capacity * 2u;
        if (capacidade > MAX_REGISTROS_DIVIDA_INTERESTADUAL)
            capacidade = MAX_REGISTROS_DIVIDA_INTERESTADUAL;
        if (capacidade <= pilha->capacity ||
            capacidade > SIZE_MAX / sizeof(*itens)) {
            errno = EOVERFLOW;
            return -1;
        }
        itens = realloc(pilha->items, capacidade * sizeof(*itens));
        if (itens == NULL)
            return -1;
        pilha->items = itens;
        pilha->capacity = capacidade;
    }
    pos_credor = debt_index(credor, servico);
    pos_devedor = debt_index(devedor, servico);
    saldo = (int64_t)repasse->dividas_estaduais[pos_credor] + quantidade;
    if (saldo < INT32_MIN || saldo > INT32_MAX) {
        errno = ERANGE;
        return -1;
    }
    repasse->dividas_estaduais[pos_credor] = (int32_t)saldo;
    saldo = (int64_t)repasse->dividas_estaduais[pos_devedor] - quantidade;
    if (saldo < INT32_MIN || saldo > INT32_MAX) {
        repasse->dividas_estaduais[pos_credor] -= (int32_t)quantidade;
        errno = ERANGE;
        return -1;
    }
    repasse->dividas_estaduais[pos_devedor] = (int32_t)saldo;
    itens = &pilha->items[pilha->size++];
    memset(itens, 0, sizeof(*itens));
    itens->estado_credor = credor;
    itens->estado_devedor = devedor;
    itens->servico = (uint8_t)servico;
    itens->quantidade = quantidade;
    return 0;
}

static int adicionar_divida_municipal_recebida(
    struct diario_repasse_federacao *repasse, uint8_t credor,
    uint8_t devedor, uint16_t municipio, uint32_t consultas,
    uint32_t vacinas)
{
    struct pilha_dividas_municipais_recebidas *pilha =
        &repasse->pilha_dividas_municipais_recebidas;
    struct registro_divida_municipal_recebida *itens;
    size_t i;
    if (credor >= MAX_STATES || devedor >= MAX_STATES || credor == devedor ||
        !datasus_municipality_local_index(devedor, municipio, NULL) ||
        (consultas == 0u && vacinas == 0u) ||
        pilha->size >= MAX_REGISTROS_DIVIDA_MUNICIPAL) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0u; i < pilha->size; ++i) {
        const struct registro_divida_municipal_recebida *existente =
            &pilha->items[i];
        if (existente->estado_credor == credor &&
            existente->municipio_global_devedor == municipio) {
            errno = EEXIST;
            return -1;
        }
    }
    if (pilha->size == pilha->capacity) {
        size_t capacidade = pilha->capacity == 0u ? 32u : pilha->capacity * 2u;
        if (capacidade > MAX_REGISTROS_DIVIDA_MUNICIPAL)
            capacidade = MAX_REGISTROS_DIVIDA_MUNICIPAL;
        if (capacidade <= pilha->capacity ||
            capacidade > SIZE_MAX / sizeof(*itens)) {
            errno = EOVERFLOW;
            return -1;
        }
        itens = realloc(pilha->items, capacidade * sizeof(*itens));
        if (itens == NULL)
            return -1;
        pilha->items = itens;
        pilha->capacity = capacidade;
    }
    itens = &pilha->items[pilha->size++];
    memset(itens, 0, sizeof(*itens));
    itens->estado_credor = credor;
    itens->estado_devedor = devedor;
    itens->municipio_global_devedor = municipio;
    itens->quantidade[CONSULTA] = consultas;
    itens->quantidade[VACINA] = vacinas;
    return 0;
}

static int validar_diario_repasse(const struct diario_repasse_federacao *r)
{
    size_t i, j;
    unsigned int estado, devedor, servico;
    if ((r->pilha_dividas_interestaduais.size != 0u &&
         r->pilha_dividas_interestaduais.items == NULL) ||
        (r->pilha_dividas_municipais_recebidas.size != 0u &&
         r->pilha_dividas_municipais_recebidas.items == NULL) ||
        (r->debitos_municipais_agrupados.size != 0u &&
         r->debitos_municipais_agrupados.items == NULL) ||
        r->pilha_dividas_interestaduais.size >
            MAX_REGISTROS_DIVIDA_INTERESTADUAL ||
        r->pilha_dividas_municipais_recebidas.size >
            MAX_REGISTROS_DIVIDA_MUNICIPAL ||
        r->debitos_municipais_agrupados.size > MAX_MUNICIPALITIES) {
        errno = EOVERFLOW;
        return -1;
    }

    /* Os registros bilaterais formam a pilha de origem. Cada combinação
     * credor/devedor/serviço aparece uma única vez. */
    for (i = 0u; i < r->pilha_dividas_interestaduais.size; ++i) {
        const struct registro_divida_interestadual *a =
            &r->pilha_dividas_interestaduais.items[i];
        if (a->estado_credor >= MAX_STATES || a->estado_devedor >= MAX_STATES ||
            a->estado_credor == a->estado_devedor ||
            a->servico >= SERVICE_COUNT || a->reservado != 0u ||
            a->quantidade == 0u) {
            errno = EINVAL;
            return -1;
        }
        for (j = 0u; j < i; ++j) {
            const struct registro_divida_interestadual *b =
                &r->pilha_dividas_interestaduais.items[j];
            if (a->estado_credor == b->estado_credor &&
                a->estado_devedor == b->estado_devedor &&
                a->servico == b->servico) {
                errno = EINVAL;
                return -1;
            }
        }
    }

    /* Confere as 64 posições uma de cada vez. Não cria uma segunda tabela
     * fixa de dívidas na Federação: o saldo é recalculado diretamente da pilha. */
    for (i = 0u; i < DEBT_TABLE_SIZE; ++i) {
        int64_t saldo_esperado = 0;
        estado = (unsigned int)(i / SERVICE_COUNT);
        servico = (unsigned int)(i % SERVICE_COUNT);
        for (j = 0u; j < r->pilha_dividas_interestaduais.size; ++j) {
            const struct registro_divida_interestadual *a =
                &r->pilha_dividas_interestaduais.items[j];
            if (a->servico != servico)
                continue;
            if (a->estado_credor == estado)
                saldo_esperado += (int64_t)a->quantidade;
            if (a->estado_devedor == estado)
                saldo_esperado -= (int64_t)a->quantidade;
        }
        if (r->fase == FASE_REPASSE_DISTRIBUICAO)
            saldo_esperado -= (int64_t)
                r->estados[estado].obrigacoes_municipais[servico];
        if (saldo_esperado < INT32_MIN || saldo_esperado > INT32_MAX ||
            r->dividas_estaduais[i] != (int32_t)saldo_esperado) {
            errno = EINVAL;
            return -1;
        }
    }

    /* A pilha de dívidas municipais conserva credor, devedor e ID global.
     * Cada registro municipal informado por um credor deve ser único. */
    for (i = 0u; i < r->pilha_dividas_municipais_recebidas.size; ++i) {
        const struct registro_divida_municipal_recebida *a =
            &r->pilha_dividas_municipais_recebidas.items[i];
        if (a->estado_credor >= MAX_STATES || a->estado_devedor >= MAX_STATES ||
            a->estado_credor == a->estado_devedor ||
            !datasus_municipality_local_index(a->estado_devedor,
                a->municipio_global_devedor, NULL) ||
            (a->quantidade[CONSULTA] == 0u &&
             a->quantidade[VACINA] == 0u) ||
            (r->ativo != 0u &&
             (r->estados_coletados & (UINT32_C(1) << a->estado_credor)) == 0u)) {
            errno = EINVAL;
            return -1;
        }
        for (j = 0u; j < i; ++j) {
            const struct registro_divida_municipal_recebida *b =
                &r->pilha_dividas_municipais_recebidas.items[j];
            if (a->estado_credor == b->estado_credor &&
                a->municipio_global_devedor == b->municipio_global_devedor) {
                errno = EINVAL;
                return -1;
            }
        }
    }

    /* Consistência bilateral: soma os registros municipais para cada relação
     * credor/devedor/serviço e compara com o único registro bilateral. */
    for (estado = 0u; estado < MAX_STATES; ++estado) {
        for (devedor = 0u; devedor < MAX_STATES; ++devedor) {
            if (estado == devedor)
                continue;
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                uint64_t total_municipal = 0u;
                uint64_t total_bilateral = 0u;
                for (i = 0u; i < r->pilha_dividas_municipais_recebidas.size; ++i) {
                    const struct registro_divida_municipal_recebida *a =
                        &r->pilha_dividas_municipais_recebidas.items[i];
                    if (a->estado_credor == estado &&
                        a->estado_devedor == devedor) {
                        total_municipal += a->quantidade[servico];
                    }
                }
                for (i = 0u; i < r->pilha_dividas_interestaduais.size; ++i) {
                    const struct registro_divida_interestadual *a =
                        &r->pilha_dividas_interestaduais.items[i];
                    if (a->estado_credor == estado &&
                        a->estado_devedor == devedor && a->servico == servico)
                        total_bilateral = a->quantidade;
                }
                if (total_municipal != total_bilateral) {
                    errno = EPROTO;
                    return -1;
                }
            }
        }
    }

    /* Durante a distribuição, confere o agrupamento por ID global sem manter
     * vetores auxiliares fixos de dívidas municipais. */
    if (r->fase == FASE_REPASSE_DISTRIBUICAO) {
        for (estado = 0u; estado <= MAX_GLOBAL_MUNICIPALITY_ID; ++estado) {
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                uint64_t total_recebido = 0u;
                uint64_t total_agrupado = 0u;
                for (i = 0u; i < r->pilha_dividas_municipais_recebidas.size; ++i) {
                    const struct registro_divida_municipal_recebida *a =
                        &r->pilha_dividas_municipais_recebidas.items[i];
                    if (a->municipio_global_devedor == estado)
                        total_recebido += a->quantidade[servico];
                }
                for (i = 0u; i < r->debitos_municipais_agrupados.size; ++i) {
                    const struct datasus_municipal_debt *a =
                        &r->debitos_municipais_agrupados.items[i];
                    if (a->debtor_municipality_global == estado)
                        total_agrupado = a->quantity[servico];
                }
                if (total_recebido != total_agrupado) {
                    errno = EPROTO;
                    return -1;
                }
            }
        }
    }

    for (i = 0u; i < r->debitos_municipais_agrupados.size; ++i) {
        const struct datasus_municipal_debt *a =
            &r->debitos_municipais_agrupados.items[i];
        if (a->debtor_state >= MAX_STATES || a->reserved != 0u ||
            !datasus_municipality_local_index(a->debtor_state,
                a->debtor_municipality_global, NULL) ||
            (a->quantity[CONSULTA] == 0u && a->quantity[VACINA] == 0u)) {
            errno = EINVAL;
            return -1;
        }
        for (j = 0u; j < i; ++j) {
            const struct datasus_municipal_debt *b =
                &r->debitos_municipais_agrupados.items[j];
            if (a->debtor_municipality_global ==
                b->debtor_municipality_global) {
                errno = EINVAL;
                return -1;
            }
        }
    }

    if ((r->estados_enviados & ~r->estados_participantes) != 0u ||
        (r->estados_enviados & ~r->estados_coletados) != 0u ||
        (r->estados_confirmados & ~r->estados_enviados) != 0u) {
        errno = EINVAL;
        return -1;
    }
    for (estado = 0u; estado < MAX_STATES; ++estado) {
        uint32_t bit = UINT32_C(1) << estado;
        uint32_t etapa = r->etapa_estados[estado];
        const struct controle_estado_repasse *controle = &r->estados[estado];
        if (controle->id_estado != estado ||
            controle->relatorio_recebido !=
                ((r->estados_coletados & bit) != 0u) ||
            controle->compensacao_enviada !=
                ((r->estados_enviados & bit) != 0u) ||
            controle->recebimento_confirmado !=
                ((r->estados_confirmados & bit) != 0u) ||
            controle->ultima_etapa != etapa ||
            etapa > ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO ||
            (etapa >= ETAPA_ESTADO_RELATORIO_RECEBIDO &&
             (r->estados_coletados & bit) == 0u) ||
            (etapa >= ETAPA_ESTADO_COMPENSACAO_ENVIADA &&
             (r->estados_enviados & bit) == 0u) ||
            (etapa == ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO &&
             (r->estados_confirmados & bit) == 0u) ||
            ((r->estados_confirmados & bit) != 0u &&
             etapa != ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO) ||
            ((r->estados_participantes & bit) == 0u &&
             etapa != ETAPA_ESTADO_NENHUMA)) {
            errno = EINVAL;
            return -1;
        }
    }
    return 0;
}

static void sincronizar_vetor_controle_estado(
    struct diario_repasse_federacao *repasse)
{
    unsigned int estado;
    for (estado = 0u; estado < MAX_STATES; ++estado) {
        uint32_t bit = UINT32_C(1) << estado;
        repasse->estados[estado].id_estado = estado;
        repasse->estados[estado].relatorio_recebido =
            (repasse->estados_coletados & bit) != 0u;
        repasse->estados[estado].compensacao_enviada =
            (repasse->estados_enviados & bit) != 0u;
        repasse->estados[estado].recebimento_confirmado =
            (repasse->estados_confirmados & bit) != 0u;
        repasse->estados[estado].ultima_etapa = repasse->etapa_estados[estado];
    }
}

static int salvar_diario_federacao(struct dados_federacao *dados)
{
    struct diario_repasse_federacao *r = &dados->repasse;
    struct diario_repasse_federacao_prefixo_persistido cabecalho;
    uint8_t *buffer;
    size_t bytes_bilateral, bytes_municipais, bytes_agrupados, total;
    struct controle_estado_repasse_status_persistido controles[MAX_STATES];
    size_t bytes_controle_extra = sizeof(r->estados_enviados) +
                                  sizeof(r->etapa_estados) + sizeof(controles);
    size_t cursor;
    sincronizar_vetor_controle_estado(r);
    if (validar_diario_repasse(r) < 0 ||
        r->pilha_dividas_interestaduais.size > UINT32_MAX ||
        r->pilha_dividas_municipais_recebidas.size > UINT32_MAX ||
        r->debitos_municipais_agrupados.size > UINT32_MAX) {
        if (errno == 0)
            errno = EOVERFLOW;
        return -1;
    }
    memset(&cabecalho, 0, sizeof(cabecalho));
    cabecalho.marca = r->marca;
    cabecalho.versao = VERSAO_REPASSE_FEDERACAO;
    cabecalho.ativo = r->ativo;
    cabecalho.fase = r->fase;
    cabecalho.estados_participantes = r->estados_participantes;
    cabecalho.estados_coletados = r->estados_coletados;
    cabecalho.estados_confirmados = r->estados_confirmados;
    cabecalho.estados_inativos = r->estados_inativos;
    cabecalho.prazo_retorno_unix = r->prazo_retorno_unix;
    cabecalho.proximo_ciclo = r->proximo_ciclo;
    cabecalho.ciclo_atual = r->ciclo_atual;
    cabecalho.ultimo_ciclo_concluido = r->ultimo_ciclo_concluido;
    memcpy(cabecalho.dividas_estaduais, r->dividas_estaduais,
           sizeof(cabecalho.dividas_estaduais));
    memset(controles, 0, sizeof(controles));
    for (size_t estado = 0u; estado < MAX_STATES; ++estado) {
        cabecalho.estados[estado].obrigacoes_municipais[CONSULTA] =
            r->estados[estado].obrigacoes_municipais[CONSULTA];
        cabecalho.estados[estado].obrigacoes_municipais[VACINA] =
            r->estados[estado].obrigacoes_municipais[VACINA];
        cabecalho.estados[estado].cotas[CONSULTA] =
            r->estados[estado].cotas[CONSULTA];
        cabecalho.estados[estado].cotas[VACINA] =
            r->estados[estado].cotas[VACINA];
        cabecalho.estados[estado].deficit_estadual[CONSULTA] =
            r->estados[estado].deficit_estadual[CONSULTA];
        cabecalho.estados[estado].deficit_estadual[VACINA] =
            r->estados[estado].deficit_estadual[VACINA];
        controles[estado].id_estado = r->estados[estado].id_estado;
        controles[estado].relatorio_recebido =
            r->estados[estado].relatorio_recebido;
        controles[estado].compensacao_enviada =
            r->estados[estado].compensacao_enviada;
        controles[estado].recebimento_confirmado =
            r->estados[estado].recebimento_confirmado;
        controles[estado].ultima_etapa = r->estados[estado].ultima_etapa;
    }
    cabecalho.quantidade_dividas_interestaduais =
        (uint32_t)r->pilha_dividas_interestaduais.size;
    cabecalho.quantidade_dividas_municipais_recebidas =
        (uint32_t)r->pilha_dividas_municipais_recebidas.size;
    cabecalho.quantidade_debitos_municipais_agrupados =
        (uint32_t)r->debitos_municipais_agrupados.size;

    bytes_bilateral = r->pilha_dividas_interestaduais.size *
                      sizeof(*r->pilha_dividas_interestaduais.items);
    bytes_municipais = r->pilha_dividas_municipais_recebidas.size *
                       sizeof(*r->pilha_dividas_municipais_recebidas.items);
    bytes_agrupados = r->debitos_municipais_agrupados.size *
                      sizeof(*r->debitos_municipais_agrupados.items);
    if (bytes_controle_extra > SIZE_MAX - sizeof(cabecalho) ||
        bytes_bilateral > SIZE_MAX - sizeof(cabecalho) - bytes_controle_extra ||
        bytes_municipais > SIZE_MAX - sizeof(cabecalho) - bytes_controle_extra -
                               bytes_bilateral ||
        bytes_agrupados > SIZE_MAX - sizeof(cabecalho) - bytes_controle_extra -
                              bytes_bilateral - bytes_municipais) {
        errno = EOVERFLOW;
        return -1;
    }
    total = sizeof(cabecalho) + bytes_controle_extra + bytes_bilateral +
            bytes_municipais + bytes_agrupados;
    buffer = malloc(total);
    if (buffer == NULL)
        return -1;
    memcpy(buffer, &cabecalho, sizeof(cabecalho));
    cursor = sizeof(cabecalho);
    memcpy(buffer + cursor, &r->estados_enviados, sizeof(r->estados_enviados));
    cursor += sizeof(r->estados_enviados);
    memcpy(buffer + cursor, r->etapa_estados, sizeof(r->etapa_estados));
    cursor += sizeof(r->etapa_estados);
    memcpy(buffer + cursor, controles, sizeof(controles));
    cursor += sizeof(controles);
    if (bytes_bilateral != 0u) {
        memcpy(buffer + cursor, r->pilha_dividas_interestaduais.items,
               bytes_bilateral);
        cursor += bytes_bilateral;
    }
    if (bytes_municipais != 0u) {
        memcpy(buffer + cursor, r->pilha_dividas_municipais_recebidas.items,
               bytes_municipais);
        cursor += bytes_municipais;
    }
    if (bytes_agrupados != 0u)
        memcpy(buffer + cursor, r->debitos_municipais_agrupados.items,
               bytes_agrupados);
    {
        int resultado = save_file_atomic(dados->caminho_repasse, buffer, total);
        int erro = errno;
        free(buffer);
        errno = erro;
        return resultado;
    }
}

static int ler_diario_repasse_atual(struct dados_federacao *dados)
{
    struct stat info;
    struct diario_repasse_federacao_prefixo_persistido cabecalho;
    uint8_t *buffer = NULL;
    size_t bytes_bilateral, bytes_municipais, bytes_agrupados, esperado;
    size_t bytes_controle_extra = 0u, tamanho_cabecalho;
    uint32_t estados_enviados = 0u;
    uint32_t etapa_estados[MAX_STATES] = {0};
    struct controle_estado_repasse_status_persistido controles[MAX_STATES] = {{0}};
    size_t cursor;
    int fd;
    size_t lidos = 0u;
    if (stat(dados->caminho_repasse, &info) < 0)
        return errno == ENOENT ? 0 : -1;
    fd = open(dados->caminho_repasse, O_RDONLY);
    if (fd < 0)
        return -1;
    if (read(fd, &cabecalho, sizeof(cabecalho)) != (ssize_t)sizeof(cabecalho)) {
        int erro = errno == 0 ? EIO : errno;
        close(fd);
        errno = erro;
        return -1;
    }
    if (cabecalho.marca != MARCA_REPASSE_FEDERACAO ||
        (cabecalho.versao != VERSAO_REPASSE_FEDERACAO &&
         cabecalho.versao != VERSAO_REPASSE_FEDERACAO_V6 &&
         cabecalho.versao != VERSAO_REPASSE_FEDERACAO_V5)) {
        close(fd);
        return 0;
    }
    if (cabecalho.versao >= VERSAO_REPASSE_FEDERACAO_V6) {
        bytes_controle_extra = sizeof(estados_enviados) + sizeof(etapa_estados);
        if (cabecalho.versao == VERSAO_REPASSE_FEDERACAO)
            bytes_controle_extra += sizeof(controles);
    }
    tamanho_cabecalho = sizeof(cabecalho) + bytes_controle_extra;
    if (cabecalho.quantidade_dividas_interestaduais >
            MAX_REGISTROS_DIVIDA_INTERESTADUAL ||
        cabecalho.quantidade_dividas_municipais_recebidas >
            MAX_REGISTROS_DIVIDA_MUNICIPAL ||
        cabecalho.quantidade_debitos_municipais_agrupados > MAX_MUNICIPALITIES) {
        close(fd);
        errno = EOVERFLOW;
        return -1;
    }
    bytes_bilateral = (size_t)cabecalho.quantidade_dividas_interestaduais *
                      sizeof(struct registro_divida_interestadual);
    bytes_municipais = (size_t)cabecalho.quantidade_dividas_municipais_recebidas *
                       sizeof(struct registro_divida_municipal_recebida);
    bytes_agrupados = (size_t)cabecalho.quantidade_debitos_municipais_agrupados *
                      sizeof(struct datasus_municipal_debt);
    if (bytes_bilateral > SIZE_MAX - tamanho_cabecalho ||
        bytes_municipais > SIZE_MAX - tamanho_cabecalho - bytes_bilateral ||
        bytes_agrupados > SIZE_MAX - tamanho_cabecalho - bytes_bilateral -
                             bytes_municipais) {
        close(fd);
        errno = EOVERFLOW;
        return -1;
    }
    esperado = tamanho_cabecalho + bytes_bilateral + bytes_municipais +
               bytes_agrupados;
    if ((uintmax_t)info.st_size != (uintmax_t)esperado) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    buffer = malloc(esperado);
    if (buffer == NULL) {
        close(fd);
        return -1;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        int erro = errno;
        free(buffer);
        close(fd);
        errno = erro;
        return -1;
    }
    while (lidos < esperado) {
        ssize_t n = read(fd, buffer + lidos, esperado - lidos);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0) {
            int erro = n == 0 ? EIO : errno;
            free(buffer);
            close(fd);
            errno = erro;
            return -1;
        }
        lidos += (size_t)n;
    }
    if (close(fd) < 0) {
        free(buffer);
        return -1;
    }
    memcpy(&cabecalho, buffer, sizeof(cabecalho));
    memset(&dados->repasse, 0, sizeof(dados->repasse));
    dados->repasse.marca = cabecalho.marca;
    dados->repasse.versao = VERSAO_REPASSE_FEDERACAO;
    dados->repasse.ativo = cabecalho.ativo;
    dados->repasse.fase = cabecalho.fase;
    dados->repasse.estados_participantes = cabecalho.estados_participantes;
    dados->repasse.estados_coletados = cabecalho.estados_coletados;
    dados->repasse.estados_confirmados = cabecalho.estados_confirmados;
    dados->repasse.estados_inativos = cabecalho.estados_inativos;
    if (cabecalho.versao >= VERSAO_REPASSE_FEDERACAO_V6) {
        cursor = sizeof(cabecalho);
        memcpy(&estados_enviados, buffer + cursor, sizeof(estados_enviados));
        cursor += sizeof(estados_enviados);
        memcpy(etapa_estados, buffer + cursor, sizeof(etapa_estados));
        cursor += sizeof(etapa_estados);
        dados->repasse.estados_enviados = estados_enviados;
        memcpy(dados->repasse.etapa_estados, etapa_estados,
               sizeof(dados->repasse.etapa_estados));
        if (cabecalho.versao == VERSAO_REPASSE_FEDERACAO) {
            memcpy(controles, buffer + cursor, sizeof(controles));
        }
    } else {
        unsigned int estado;
        /* Migração conservadora: confirmações antigas comprovam envio; os
         * envios sem ACK serão retransmitidos com o mesmo ciclo (idempotente). */
        dados->repasse.estados_enviados = cabecalho.estados_confirmados;
        for (estado = 0u; estado < MAX_STATES; ++estado) {
            uint32_t bit = UINT32_C(1) << estado;
            if ((cabecalho.estados_coletados & bit) != 0u)
                dados->repasse.etapa_estados[estado] =
                    ETAPA_ESTADO_RELATORIO_RECEBIDO;
            if ((cabecalho.estados_confirmados & bit) != 0u)
                dados->repasse.etapa_estados[estado] =
                    ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO;
        }
    }
    dados->repasse.prazo_retorno_unix = cabecalho.prazo_retorno_unix;
    dados->repasse.proximo_ciclo = cabecalho.proximo_ciclo;
    dados->repasse.ciclo_atual = cabecalho.ciclo_atual;
    dados->repasse.ultimo_ciclo_concluido = cabecalho.ultimo_ciclo_concluido;
    memcpy(dados->repasse.dividas_estaduais, cabecalho.dividas_estaduais,
           sizeof(dados->repasse.dividas_estaduais));
    if (cabecalho.versao == VERSAO_REPASSE_FEDERACAO_V5 &&
        dados->repasse.fase == FASE_REPASSE_DISTRIBUICAO) {
        unsigned int estado, servico;
        for (estado = 0u; estado < MAX_STATES; ++estado) {
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                size_t indice = debt_index((uint8_t)estado,
                                           (enum servico)servico);
                int64_t saldo = (int64_t)dados->repasse.dividas_estaduais[indice] -
                    (int64_t)cabecalho.estados[estado].obrigacoes_municipais[servico];
                if (saldo < INT32_MIN || saldo > INT32_MAX) {
                    errno = ERANGE;
                    goto falha;
                }
                dados->repasse.dividas_estaduais[indice] = (int32_t)saldo;
            }
        }
    }
    for (size_t estado = 0u; estado < MAX_STATES; ++estado) {
        dados->repasse.estados[estado].id_estado = (uint32_t)estado;
        dados->repasse.estados[estado].obrigacoes_municipais[CONSULTA] =
            cabecalho.estados[estado].obrigacoes_municipais[CONSULTA];
        dados->repasse.estados[estado].obrigacoes_municipais[VACINA] =
            cabecalho.estados[estado].obrigacoes_municipais[VACINA];
        dados->repasse.estados[estado].cotas[CONSULTA] =
            cabecalho.estados[estado].cotas[CONSULTA];
        dados->repasse.estados[estado].cotas[VACINA] =
            cabecalho.estados[estado].cotas[VACINA];
        dados->repasse.estados[estado].deficit_estadual[CONSULTA] =
            cabecalho.estados[estado].deficit_estadual[CONSULTA];
        dados->repasse.estados[estado].deficit_estadual[VACINA] =
            cabecalho.estados[estado].deficit_estadual[VACINA];
        if (cabecalho.versao == VERSAO_REPASSE_FEDERACAO) {
            dados->repasse.estados[estado].id_estado = controles[estado].id_estado;
            dados->repasse.estados[estado].relatorio_recebido =
                controles[estado].relatorio_recebido;
            dados->repasse.estados[estado].compensacao_enviada =
                controles[estado].compensacao_enviada;
            dados->repasse.estados[estado].recebimento_confirmado =
                controles[estado].recebimento_confirmado;
            dados->repasse.estados[estado].ultima_etapa =
                controles[estado].ultima_etapa;
        } else {
            uint32_t bit = UINT32_C(1) << estado;
            dados->repasse.estados[estado].relatorio_recebido =
                (dados->repasse.estados_coletados & bit) != 0u;
            dados->repasse.estados[estado].compensacao_enviada =
                (dados->repasse.estados_enviados & bit) != 0u;
            dados->repasse.estados[estado].recebimento_confirmado =
                (dados->repasse.estados_confirmados & bit) != 0u;
            dados->repasse.estados[estado].ultima_etapa =
                dados->repasse.etapa_estados[estado];
        }
    }
    cursor = tamanho_cabecalho;
    if (bytes_bilateral != 0u) {
        dados->repasse.pilha_dividas_interestaduais.items = malloc(bytes_bilateral);
        if (dados->repasse.pilha_dividas_interestaduais.items == NULL)
            goto falha;
        memcpy(dados->repasse.pilha_dividas_interestaduais.items,
               buffer + cursor, bytes_bilateral);
        dados->repasse.pilha_dividas_interestaduais.size =
            dados->repasse.pilha_dividas_interestaduais.capacity =
                cabecalho.quantidade_dividas_interestaduais;
        cursor += bytes_bilateral;
    }
    if (bytes_municipais != 0u) {
        dados->repasse.pilha_dividas_municipais_recebidas.items =
            malloc(bytes_municipais);
        if (dados->repasse.pilha_dividas_municipais_recebidas.items == NULL)
            goto falha;
        memcpy(dados->repasse.pilha_dividas_municipais_recebidas.items,
               buffer + cursor, bytes_municipais);
        dados->repasse.pilha_dividas_municipais_recebidas.size =
            dados->repasse.pilha_dividas_municipais_recebidas.capacity =
                cabecalho.quantidade_dividas_municipais_recebidas;
        cursor += bytes_municipais;
    }
    if (bytes_agrupados != 0u) {
        dados->repasse.debitos_municipais_agrupados.items = malloc(bytes_agrupados);
        if (dados->repasse.debitos_municipais_agrupados.items == NULL)
            goto falha;
        memcpy(dados->repasse.debitos_municipais_agrupados.items,
               buffer + cursor, bytes_agrupados);
        dados->repasse.debitos_municipais_agrupados.size =
            dados->repasse.debitos_municipais_agrupados.capacity =
                cabecalho.quantidade_debitos_municipais_agrupados;
    }
    free(buffer);
    if (validar_diario_repasse(&dados->repasse) < 0)
        goto falha_sem_buffer;
    if ((cabecalho.versao == VERSAO_REPASSE_FEDERACAO_V5 ||
         cabecalho.versao == VERSAO_REPASSE_FEDERACAO_V6) &&
        salvar_diario_federacao(dados) < 0)
        goto falha_sem_buffer;
    return 1;

falha:
    free(buffer);
falha_sem_buffer:
    destruir_pilhas_repasse(&dados->repasse);
    return -1;
}

static int importar_diario_legado_v4(
    struct dados_federacao *dados, const struct diario_repasse_federacao_v4 *a)
{
    unsigned int credor, devedor, servico;
    unsigned int municipio;
    struct diario_repasse_federacao *r = &dados->repasse;
    memset(r, 0, sizeof(*r));
    r->marca = a->marca;
    r->versao = VERSAO_REPASSE_FEDERACAO;
    r->ativo = a->ativo;
    r->fase = a->fase;
    r->estados_participantes = a->estados_participantes;
    r->estados_coletados = a->estados_coletados;
    r->estados_confirmados = a->estados_confirmados;
    r->estados_inativos = a->estados_inativos;
    r->estados_enviados = a->estados_confirmados;
    {
        unsigned int estado;
        for (estado = 0u; estado < MAX_STATES; ++estado) {
            uint32_t bit = UINT32_C(1) << estado;
            if ((a->estados_coletados & bit) != 0u)
                r->etapa_estados[estado] = ETAPA_ESTADO_RELATORIO_RECEBIDO;
            if ((a->estados_confirmados & bit) != 0u)
                r->etapa_estados[estado] = ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO;
        }
    }
    r->prazo_retorno_unix = a->prazo_retorno_unix;
    r->proximo_ciclo = a->proximo_ciclo;
    r->ciclo_atual = a->ciclo_atual;
    r->ultimo_ciclo_concluido = a->ultimo_ciclo_concluido;
    for (credor = 0u; credor < MAX_STATES; ++credor) {
        memcpy(r->estados[credor].obrigacoes_municipais,
               a->obrigacoes_municipais[credor],
               sizeof(r->estados[credor].obrigacoes_municipais));
        memcpy(r->estados[credor].cotas, a->cotas[credor],
               sizeof(r->estados[credor].cotas));
        memcpy(r->estados[credor].deficit_estadual,
               a->deficit_estadual[credor],
               sizeof(r->estados[credor].deficit_estadual));
        for (devedor = 0u; devedor < MAX_STATES; ++devedor) {
            if (devedor == credor)
                continue;
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                uint32_t quantidade = (uint32_t)a->tabelas[credor][
                    debt_index((uint8_t)devedor, (enum servico)servico)];
                if (quantidade != 0u && adicionar_divida_interestadual(
                        r, (uint8_t)credor, (uint8_t)devedor,
                        (enum servico)servico, quantidade) < 0)
                    return -1;
            }
        }
        for (municipio = 0u; municipio < MAX_MUNICIPALITIES; ++municipio) {
            uint32_t consultas = a->dividas_municipais[credor][municipio][CONSULTA];
            uint32_t vacinas = a->dividas_municipais[credor][municipio][VACINA];
            uint8_t estado_devedor = (uint8_t)(municipio / MUNICIPALITIES_PER_STATE);
            unsigned int indice_local = municipio % MUNICIPALITIES_PER_STATE;
            uint16_t id_global = datasus_municipality_global_id(
                estado_devedor, indice_local);
            if ((consultas != 0u || vacinas != 0u) &&
                adicionar_divida_municipal_recebida(
                    r, (uint8_t)credor, estado_devedor, id_global,
                    consultas, vacinas) < 0)
                return -1;
        }
    }
    for (devedor = 0u; devedor < MAX_STATES; ++devedor) {
        for (municipio = 0u; municipio < MUNICIPALITIES_PER_STATE; ++municipio) {
            unsigned int legacy_global = devedor * MUNICIPALITIES_PER_STATE + municipio;
            uint16_t global_id = datasus_municipality_global_id(devedor, municipio);
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                uint32_t quantidade = a->debitos_municipais[devedor][legacy_global][servico];
                if (quantidade != 0u && datasus_debt_stack_add(
                        &r->debitos_municipais_agrupados, (uint8_t)devedor,
                        global_id, (enum servico)servico,
                        quantidade) < 0)
                    return -1;
            }
        }
    }
    if (r->fase == FASE_REPASSE_DISTRIBUICAO) {
        for (devedor = 0u; devedor < MAX_STATES; ++devedor) {
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                size_t indice = debt_index((uint8_t)devedor,
                                           (enum servico)servico);
                int64_t saldo = (int64_t)r->dividas_estaduais[indice] -
                    (int64_t)r->estados[devedor].obrigacoes_municipais[servico];
                if (saldo < INT32_MIN || saldo > INT32_MAX) {
                    errno = ERANGE;
                    return -1;
                }
                r->dividas_estaduais[indice] = (int32_t)saldo;
            }
        }
    }
    return 0;
}

static int carregar_diario_federacao(struct dados_federacao *dados,
                                     const char *diretorio_dados)
{
    char diretorio[PATH_MAX];
    int resultado;
    if (snprintf(diretorio, sizeof(diretorio), "%s/federacao",
                 diretorio_dados) >= (int)sizeof(diretorio) ||
        snprintf(dados->caminho_repasse, sizeof(dados->caminho_repasse),
                 "%s/repasse_persistente.bin", diretorio) >=
                 (int)sizeof(dados->caminho_repasse)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (ensure_directory(diretorio) < 0)
        return -1;
    memset(&dados->repasse, 0, sizeof(dados->repasse));
    resultado = ler_diario_repasse_atual(dados);
    if (resultado < 0)
        return -1;
    if (resultado == 1)
        goto validar;

    {
        struct diario_repasse_federacao_v4 antigo_v4;
        resultado = load_file_exact(dados->caminho_repasse, &antigo_v4,
                                    sizeof(antigo_v4));
        if (resultado == 1 && antigo_v4.marca == MARCA_REPASSE_FEDERACAO &&
            antigo_v4.versao == VERSAO_REPASSE_FEDERACAO_V4) {
            if (importar_diario_legado_v4(dados, &antigo_v4) < 0)
                return -1;
            return salvar_diario_federacao(dados);
        }
    }
    {
        struct diario_repasse_federacao_v3 antigo_v3;
        resultado = load_file_exact(dados->caminho_repasse, &antigo_v3,
                                    sizeof(antigo_v3));
        if (resultado == 1 && antigo_v3.marca == MARCA_REPASSE_FEDERACAO &&
            antigo_v3.versao == VERSAO_REPASSE_FEDERACAO_V3) {
            struct diario_repasse_federacao_v4 convertido;
            memset(&convertido, 0, sizeof(convertido));
            convertido.marca = antigo_v3.marca;
            convertido.versao = VERSAO_REPASSE_FEDERACAO_V4;
            convertido.ativo = antigo_v3.ativo;
            convertido.fase = antigo_v3.fase;
            convertido.estados_participantes = antigo_v3.estados_participantes;
            convertido.estados_coletados = antigo_v3.estados_coletados;
            convertido.estados_confirmados = antigo_v3.estados_confirmados;
            convertido.proximo_ciclo = antigo_v3.proximo_ciclo;
            convertido.ciclo_atual = antigo_v3.ciclo_atual;
            convertido.ultimo_ciclo_concluido = antigo_v3.ultimo_ciclo_concluido;
            memcpy(convertido.tabelas, antigo_v3.tabelas, sizeof(convertido.tabelas));
            memcpy(convertido.obrigacoes_municipais, antigo_v3.obrigacoes_municipais,
                   sizeof(convertido.obrigacoes_municipais));
            memcpy(convertido.dividas_municipais, antigo_v3.dividas_municipais,
                   sizeof(convertido.dividas_municipais));
            memcpy(convertido.cotas, antigo_v3.cotas, sizeof(convertido.cotas));
            memcpy(convertido.deficit_estadual, antigo_v3.deficit_estadual,
                   sizeof(convertido.deficit_estadual));
            memcpy(convertido.debitos_municipais, antigo_v3.debitos_municipais,
                   sizeof(convertido.debitos_municipais));
            if (convertido.ativo != 0u)
                convertido.prazo_retorno_unix = (uint64_t)time(NULL) +
                    PRAZO_RETORNO_ESTADO_SEGUNDOS;
            if (importar_diario_legado_v4(dados, &convertido) < 0)
                return -1;
            return salvar_diario_federacao(dados);
        }
    }
    {
        struct diario_repasse_federacao_v2 antigo_v2;
        resultado = load_file_exact(dados->caminho_repasse, &antigo_v2,
                                    sizeof(antigo_v2));
        if (resultado == 1 && antigo_v2.marca == MARCA_REPASSE_FEDERACAO &&
            antigo_v2.versao == VERSAO_REPASSE_FEDERACAO_V2) {
            struct diario_repasse_federacao_v4 convertido;
            unsigned int estado, posicao;
            for (estado = 0u; estado < MAX_STATES; ++estado) {
                for (posicao = 0u; posicao < DEBT_TABLE_SIZE; ++posicao) {
                    if (antigo_v2.tabelas[estado][posicao] != 0) {
                        /* v2 não armazenava a pilha municipal correspondente;
                         * atribuir essas dívidas a Municípios seria inventar dados. */
                        errno = ENOTSUP;
                        return -1;
                    }
                }
            }
            memset(&convertido, 0, sizeof(convertido));
            convertido.marca = antigo_v2.marca;
            convertido.versao = VERSAO_REPASSE_FEDERACAO_V4;
            convertido.ativo = antigo_v2.ativo;
            convertido.fase = antigo_v2.fase;
            convertido.estados_participantes = antigo_v2.estados_participantes;
            convertido.estados_coletados = antigo_v2.estados_coletados;
            convertido.estados_confirmados = antigo_v2.estados_confirmados;
            convertido.proximo_ciclo = antigo_v2.proximo_ciclo;
            convertido.ciclo_atual = antigo_v2.ciclo_atual;
            convertido.ultimo_ciclo_concluido = antigo_v2.ultimo_ciclo_concluido;
            memcpy(convertido.tabelas, antigo_v2.tabelas, sizeof(convertido.tabelas));
            memcpy(convertido.cotas, antigo_v2.cotas, sizeof(convertido.cotas));
            if (convertido.ativo != 0u)
                convertido.prazo_retorno_unix = (uint64_t)time(NULL) +
                    PRAZO_RETORNO_ESTADO_SEGUNDOS;
            if (importar_diario_legado_v4(dados, &convertido) < 0)
                return -1;
            return salvar_diario_federacao(dados);
        }
    }
    {
        struct diario_repasse_federacao_v1 antigo;
        resultado = load_file_exact(dados->caminho_repasse, &antigo,
                                    sizeof(antigo));
        if (resultado == 1 && antigo.marca == MARCA_REPASSE_FEDERACAO &&
            antigo.versao == 1u) {
            struct diario_repasse_federacao_v4 convertido;
            unsigned int estado, indice;
            for (estado = 0u; estado < MAX_STATES; ++estado) {
                for (indice = 0u; indice < DEBT_TABLE_SIZE; ++indice) {
                    if (antigo.tabelas[estado][indice] != 0u) {
                        /* v1 não contém a origem municipal dessas dívidas. */
                        errno = ENOTSUP;
                        return -1;
                    }
                }
            }
            memset(&convertido, 0, sizeof(convertido));
            convertido.marca = antigo.marca;
            convertido.versao = VERSAO_REPASSE_FEDERACAO_V4;
            convertido.ativo = antigo.ativo;
            convertido.fase = antigo.fase;
            convertido.estados_participantes = antigo.estados_participantes;
            convertido.estados_coletados = antigo.estados_coletados;
            convertido.estados_confirmados = antigo.estados_confirmados;
            convertido.proximo_ciclo = antigo.proximo_ciclo;
            convertido.ciclo_atual = antigo.ciclo_atual;
            convertido.ultimo_ciclo_concluido = antigo.ultimo_ciclo_concluido;
            for (estado = 0u; estado < MAX_STATES; ++estado)
                for (indice = 0u; indice < DEBT_TABLE_SIZE; ++indice)
                    convertido.tabelas[estado][indice] = antigo.tabelas[estado][indice];
            memcpy(convertido.cotas, antigo.cotas, sizeof(convertido.cotas));
            if (convertido.ativo != 0u)
                convertido.prazo_retorno_unix = (uint64_t)time(NULL) +
                    PRAZO_RETORNO_ESTADO_SEGUNDOS;
            if (importar_diario_legado_v4(dados, &convertido) < 0)
                return -1;
            return salvar_diario_federacao(dados);
        }
    }
    if (resultado < 0) {
        errno = EINVAL;
        return -1;
    }
    dados->repasse.marca = MARCA_REPASSE_FEDERACAO;
    dados->repasse.versao = VERSAO_REPASSE_FEDERACAO;
    dados->repasse.proximo_ciclo = (uint64_t)time(NULL) * UINT64_C(1000000);
    if (dados->repasse.proximo_ciclo == 0u)
        dados->repasse.proximo_ciclo = 1u;
    return salvar_diario_federacao(dados);

validar:
    if (dados->repasse.marca != MARCA_REPASSE_FEDERACAO ||
        dados->repasse.versao != VERSAO_REPASSE_FEDERACAO ||
        dados->repasse.ativo > 1u || dados->repasse.proximo_ciclo == 0u ||
        dados->repasse.proximo_ciclo <= dados->repasse.ultimo_ciclo_concluido ||
        (dados->repasse.ativo != 0u &&
         (dados->repasse.ciclo_atual == 0u ||
          dados->repasse.ciclo_atual == UINT64_MAX ||
          dados->repasse.ciclo_atual <= dados->repasse.ultimo_ciclo_concluido ||
          dados->repasse.proximo_ciclo <= dados->repasse.ciclo_atual ||
          (dados->repasse.fase != FASE_REPASSE_COLETA &&
           dados->repasse.fase != FASE_REPASSE_DISTRIBUICAO) ||
          dados->repasse.estados_participantes == 0u ||
          (dados->repasse.estados_inativos & ~dados->repasse.estados_participantes) != 0u ||
          (dados->repasse.estados_coletados & ~dados->repasse.estados_participantes) != 0u ||
          (dados->repasse.estados_confirmados & ~dados->repasse.estados_participantes) != 0u ||
          (dados->repasse.estados_confirmados & ~dados->repasse.estados_coletados) != 0u ||
          (dados->repasse.fase == FASE_REPASSE_COLETA &&
           dados->repasse.estados_confirmados != 0u) ||
          (dados->repasse.fase == FASE_REPASSE_DISTRIBUICAO &&
           dados->repasse.estados_coletados != dados->repasse.estados_participantes))) ||
        (dados->repasse.ativo == 0u &&
         (dados->repasse.fase != 0u || dados->repasse.estados_participantes != 0u ||
          dados->repasse.estados_coletados != 0u ||
          dados->repasse.estados_confirmados != 0u ||
          dados->repasse.estados_enviados != 0u ||
          dados->repasse.ciclo_atual != 0u || dados->repasse.estados_inativos != 0u ||
          dados->repasse.prazo_retorno_unix != 0u)) ||
        validar_diario_repasse(&dados->repasse) < 0) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static uint32_t mascarar_estados_cadastrados(
    const struct estado_conectado estados[MAX_STATES])
{
    uint32_t mascara = 0u;
    unsigned int indice;
    for (indice = 0; indice < MAX_STATES; ++indice)
        if (estados[indice].cadastrado)
            mascara |= UINT32_C(1) << indice;
    return mascara;
}

static int iniciar_diario_novo_ciclo(struct dados_federacao *dados,
                                     const struct estado_conectado estados[
                                         MAX_STATES])
{
    struct diario_repasse_federacao anterior = dados->repasse;
    struct diario_repasse_federacao novo = dados->repasse;
    uint32_t participantes = mascarar_estados_cadastrados(estados);
    uint64_t ciclo = dados->repasse.proximo_ciclo;
    memset(&novo.pilha_dividas_interestaduais, 0,
           sizeof(novo.pilha_dividas_interestaduais));
    memset(&novo.pilha_dividas_municipais_recebidas, 0,
           sizeof(novo.pilha_dividas_municipais_recebidas));
    datasus_debt_stack_init(&novo.debitos_municipais_agrupados);

    if (participantes == 0u) {
        errno = ENOTCONN;
        return -1;
    }
    if (ciclo == 0u || ciclo <= dados->repasse.ultimo_ciclo_concluido) {
        if (dados->repasse.ultimo_ciclo_concluido >= UINT64_MAX - 1u) {
            errno = ERANGE;
            return -1;
        }
        ciclo = dados->repasse.ultimo_ciclo_concluido + 1u;
    }
    if (ciclo == UINT64_MAX) {
        errno = ERANGE;
        return -1;
    }
    novo.ativo = 1u;
    novo.fase = FASE_REPASSE_COLETA;
    novo.estados_participantes = participantes;
    novo.estados_coletados = 0u;
    novo.estados_confirmados = 0u;
    novo.estados_inativos = 0u;
    novo.estados_enviados = 0u;
    memset(novo.etapa_estados, 0, sizeof(novo.etapa_estados));
    novo.prazo_retorno_unix =
        (uint64_t)time(NULL) + PRAZO_RETORNO_ESTADO_SEGUNDOS;
    novo.ciclo_atual = ciclo;
    novo.proximo_ciclo = ciclo + 1u;
    memset(novo.dividas_estaduais, 0, sizeof(novo.dividas_estaduais));
    memset(novo.estados, 0, sizeof(novo.estados));
    dados->repasse = novo;
    if (salvar_diario_federacao(dados) < 0) {
        int erro = errno;
        destruir_pilhas_repasse(&dados->repasse);
        dados->repasse = anterior;
        errno = erro;
        return -1;
    }
    destruir_pilhas_repasse(&anterior);
    printf("Federação iniciou o ciclo persistente de repasse %" PRIu64
           " para a máscara de Estados 0x%08" PRIx32 ".\n",
           ciclo, participantes);
    fflush(stdout);
    return 0;
}

static int conectar_estado(struct estado_conectado *estado,
                            uint8_t codigo_estado, unsigned int timeout_ms);
static void desconectar_estado(struct estado_conectado *estado);

static int conectar_estado_se_necessario(
    struct estado_conectado estados[MAX_STATES], unsigned int codigo_estado,
    unsigned int timeout_ms)
{
    struct estado_conectado *estado = &estados[codigo_estado];
    if (!estado->cadastrado)
        return -1;
    if (estado->descritor >= 0)
        return 0;
    return conectar_estado(estado, (uint8_t)codigo_estado, timeout_ms);
}

static int atualizar_estado_indisponivel(struct dados_federacao *dados,
                                         unsigned int codigo_estado,
                                         int conectado)
{
    struct diario_repasse_federacao *repasse = &dados->repasse;
    uint32_t bit;
    uint32_t anterior;
    time_t agora;
    if (codigo_estado >= MAX_STATES || repasse->ativo == 0u)
        return 0;
    bit = UINT32_C(1) << codigo_estado;
    if ((repasse->estados_participantes & bit) == 0u)
        return 0;
    anterior = repasse->estados_inativos;
    agora = time(NULL);
    if (conectado) {
        repasse->estados_inativos &= ~bit;
    } else if (repasse->prazo_retorno_unix == 0u ||
               (agora >= 0 &&
                (uint64_t)agora >= repasse->prazo_retorno_unix)) {
        /* Depois do consumo do deadline, uma nova queda de Estado ainda
         * pendente o torna inativo imediatamente; não há segundo prazo. */
        repasse->estados_inativos |= bit;
    }
    if (anterior == repasse->estados_inativos)
        return 0;
    if (salvar_diario_federacao(dados) < 0) {
        int erro = errno;
        repasse->estados_inativos = anterior;
        errno = erro;
        return -1;
    }
    if (!conectado && (repasse->estados_inativos & bit) != 0u) {
        if (repasse->prazo_retorno_unix == 0u) {
            fprintf(stderr,
                    "Estado %u voltou a ficar inativo durante a etapa pendente; "
                    "o retorno exige novo registro.\n", codigo_estado);
        } else {
            fprintf(stderr,
                    "Estado %u marcado inativo neste ciclo após o prazo de 4 minutos; "
                    "etapa e dívidas permanecem persistidas.\n", codigo_estado);
        }
        fflush(stderr);
    } else if (conectado && (anterior & bit) != 0u) {
        fprintf(stderr,
                "Estado %u retornou; retomando a etapa persistida do ciclo %"
                PRIu64 ".\n", codigo_estado, repasse->ciclo_atual);
        fflush(stderr);
    }
    return 0;
}

/* O prazo de retorno é um temporizador de uma única etapa: depois que
 * expirou e todos os Estados ainda pendentes foram persistidos como inativos,
 * ele deve ser consumido. Mantê-lo vencido faria poll() retornar
 * imediatamente para sempre, impedindo a Federação de atender novos
 * registros enquanto aguarda a recuperação. O ciclo, os relatórios e as
 * máscaras continuam persistidos; um novo registro dispara a retomada. */
static int consumir_prazo_retorno_se_pendentes_inativos(
    struct dados_federacao *dados, uint32_t mascara_concluidos)
{
    struct diario_repasse_federacao *repasse = &dados->repasse;
    uint32_t pendentes;
    uint32_t ainda_nao_inativos;
    uint64_t prazo_anterior;
    time_t agora;

    if (repasse->ativo == 0u || repasse->prazo_retorno_unix == 0u)
        return 0;
    agora = time(NULL);
    if (agora < 0 || (uint64_t)agora < repasse->prazo_retorno_unix)
        return 0;

    pendentes = repasse->estados_participantes & ~mascara_concluidos;
    ainda_nao_inativos = pendentes & ~repasse->estados_inativos;
    if (ainda_nao_inativos != 0u)
        return 0;

    prazo_anterior = repasse->prazo_retorno_unix;
    repasse->prazo_retorno_unix = 0u;
    if (salvar_diario_federacao(dados) < 0) {
        int erro = errno;
        repasse->prazo_retorno_unix = prazo_anterior;
        errno = erro;
        return -1;
    }
    fprintf(stderr,
            "Prazo de retorno consumido; Estados inativos aguardam novo registro "
            "sem bloquear a recepção de conexões.\n");
    fflush(stderr);
    return 0;
}

static int conectar_estado(struct estado_conectado *estado,
                           uint8_t codigo_estado, unsigned int timeout_ms)
{
    uint8_t corpo_identificacao = codigo_estado;
    struct frame resposta;
    int descritor;
    int recebido;
    struct timeval limite;

    if (estado->descritor >= 0)
        return 0;
    descritor = tcp_connect_timeout(estado->endereco, estado->porta,
                                    timeout_ms == 0u ? 5000u : timeout_ms);
    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE;
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                     sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                     sizeof(limite));
    if (send_frame(descritor, MSG_FED_HELLO,
                      &corpo_identificacao, sizeof(corpo_identificacao)) < 0) {
        close(descritor);
        return -1;
    }
    recebido = recv_frame_timeout(descritor, &resposta,
                                  timeout_ms == 0u ? 5000u : timeout_ms);
    if (recebido != 1 || resposta.type != MSG_FED_HELLO_ACK ||
        resposta.length != 1u || resposta.body[0] != 1u) {
        if (recebido == 1)
            free_frame(&resposta);
        close(descritor);
        errno = EPROTO;
        return -1;
    }
    free_frame(&resposta);
    estado->descritor = descritor;
    return 0;
}

static int cadastrar_estado(
    int servidor, struct estado_conectado estados[MAX_STATES],
    struct dados_federacao *dados)
{
    struct sockaddr_storage origem;
    socklen_t tamanho_origem = sizeof(origem);
    struct frame requisicao;
    uint8_t confirmacao = 0u;
    int codigo_cadastrado = -1;
    struct timeval limite;
    int descritor = accept(servidor, (struct sockaddr *)&origem,
                           &tamanho_origem);
    int recebido;

    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE;
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                     sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                     sizeof(limite));
    recebido = recv_frame_timeout(descritor, &requisicao, 5000u);
    if (recebido != 1) {
        close(descritor);
        return -1;
    }
    if (requisicao.type == MSG_FED_REGISTER && requisicao.length >= 4u) {
        uint8_t codigo_estado = requisicao.body[0];
        uint16_t porta = read_u16(requisicao.body + 1);
        uint8_t tamanho_endereco = requisicao.body[3];
        if (codigo_estado < MAX_STATES && porta != 0u &&
            tamanho_endereco > 0u &&
            requisicao.length == (uint32_t)(4u + tamanho_endereco) &&
            memchr(requisicao.body + 4, '\0', tamanho_endereco) == NULL) {
            struct estado_conectado *estado = &estados[codigo_estado];
            if (estado->descritor >= 0)
                close(estado->descritor);
            memcpy(estado->endereco, requisicao.body + 4, tamanho_endereco);
            estado->endereco[tamanho_endereco] = '\0';
            estado->porta = porta;
            estado->cadastrado = 1;
            estado->descritor = -1;
            codigo_cadastrado = codigo_estado;
            confirmacao = 1u;
        }
    }
    free_frame(&requisicao);
    (void)send_frame(descritor, MSG_FED_REGISTER_ACK,
                        &confirmacao, sizeof(confirmacao));
    close(descritor);
    if (codigo_cadastrado >= 0 &&
        conectar_estado(&estados[codigo_cadastrado],
                        (uint8_t)codigo_cadastrado, 5000u) == 0) {
        if (atualizar_estado_indisponivel(
                dados, (unsigned int)codigo_cadastrado, 1) < 0) {
            desconectar_estado(&estados[codigo_cadastrado]);
            return -1;
        }
    }
    return 0;
}

static void desconectar_estado(struct estado_conectado *estado)
{
    if (estado->descritor >= 0)
        close(estado->descritor);
    estado->descritor = -1;
}

static int calcular_alocacoes_completas(
    struct diario_repasse_federacao *repasse, uint32_t mascara_participantes)
{
    struct datasus_municipal_debt_stack agrupados;
    unsigned int estado;
    unsigned int servico;
    size_t i;
    datasus_debt_stack_init(&agrupados);

    if (validar_diario_repasse(repasse) < 0 ||
        mascara_participantes == 0u ||
        mascara_participantes != repasse->estados_participantes) {
        if (errno == 0)
            errno = EINVAL;
        return -1;
    }

    /* Consolida a pilha de débitos por Estado e Município global. O mesmo
     * Município pode aparecer em relatórios de vários Estados credores. */
    for (i = 0u; i < repasse->pilha_dividas_municipais_recebidas.size; ++i) {
        const struct registro_divida_municipal_recebida *registro =
            &repasse->pilha_dividas_municipais_recebidas.items[i];
        if ((mascara_participantes &
             (UINT32_C(1) << registro->estado_credor)) == 0u)
            continue;
        for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
            if (registro->quantidade[servico] != 0u &&
                datasus_debt_stack_add(
                    &agrupados, registro->estado_devedor,
                    registro->municipio_global_devedor,
                    (enum servico)servico,
                    registro->quantidade[servico]) < 0)
                goto falha;
        }
    }

    /* Calcula cada Estado diretamente das pilhas bilaterais e dos totais de
     * obrigações recebidos. A Federação não cria um vetor de relatórios por
     * Estado nem uma matriz temporária de dívidas: o vetor de 64 posições é
     * o único vetor fixo persistente de saldos estaduais. */
    for (estado = 0u; estado < MAX_STATES; ++estado) {
        uint32_t bit = UINT32_C(1) << estado;
        if ((mascara_participantes & bit) == 0u)
            continue;
        for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
            int64_t saldo = (int64_t)INITIAL_STATE_QUOTA -
                (int64_t)repasse->estados[estado].obrigacoes_municipais[servico];
            size_t indice = debt_index((uint8_t)estado,
                                      (enum servico)servico);
            for (i = 0u; i < repasse->pilha_dividas_interestaduais.size; ++i) {
                const struct registro_divida_interestadual *registro =
                    &repasse->pilha_dividas_interestaduais.items[i];
                if (registro->servico != servico)
                    continue;
                if (registro->estado_credor == estado)
                    saldo += (int64_t)registro->quantidade;
                if (registro->estado_devedor == estado)
                    saldo -= (int64_t)registro->quantidade;
            }
            {
                int64_t saldo_liquido = saldo - (int64_t)INITIAL_STATE_QUOTA;
                if (saldo_liquido < INT32_MIN || saldo_liquido > INT32_MAX) {
                    errno = ERANGE;
                    goto falha;
                }
                repasse->dividas_estaduais[indice] = (int32_t)saldo_liquido;
            }
            if (saldo < 0) {
                uint64_t deficit = (uint64_t)(-(saldo + 1)) + 1u;
                if (deficit > UINT32_MAX) {
                    errno = ERANGE;
                    goto falha;
                }
                repasse->estados[estado].cotas[servico] = 0u;
                repasse->estados[estado].deficit_estadual[servico] =
                    (uint32_t)deficit;
            } else {
                if ((uint64_t)saldo > UINT32_MAX) {
                    errno = ERANGE;
                    goto falha;
                }
                repasse->estados[estado].cotas[servico] = (uint32_t)saldo;
                repasse->estados[estado].deficit_estadual[servico] = 0u;
            }
        }
    }

    datasus_debt_stack_destroy(&repasse->debitos_municipais_agrupados);
    repasse->debitos_municipais_agrupados = agrupados;
    datasus_debt_stack_init(&agrupados);
    return 0;

falha:
    datasus_debt_stack_destroy(&agrupados);
    return -1;
}

static unsigned int timeout_restante_repasse_ms(
    const struct diario_repasse_federacao *repasse)
{
    time_t agora = time(NULL);
    uint64_t restante;
    if (repasse->prazo_retorno_unix == 0u)
        return 5000u;
    if (agora < 0 || (uint64_t)agora >= repasse->prazo_retorno_unix)
        return 0u;
    restante = repasse->prazo_retorno_unix - (uint64_t)agora;
    if (restante > UINT_MAX / 1000u)
        return UINT_MAX;
    return (unsigned int)(restante * 1000u);
}

static int realizar_repasse(
    struct dados_federacao *dados,
    struct estado_conectado estados[MAX_STATES])
{
    struct diario_repasse_federacao *repasse = &dados->repasse;
    uint32_t mascara = repasse->estados_participantes;
    unsigned int codigo_estado;

    if (repasse->ativo == 0u) {
        if (iniciar_diario_novo_ciclo(dados, estados) < 0)
            return -1;
        mascara = repasse->estados_participantes;
    }

    if (repasse->fase == FASE_REPASSE_COLETA) {
        for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
            uint32_t bit = UINT32_C(1) << codigo_estado;
            struct estado_conectado *estado = &estados[codigo_estado];
            uint8_t corpo[8];
            struct frame resposta;
            int recebido;

            if ((mascara & bit) == 0u ||
                (repasse->estados_coletados & bit) != 0u)
                continue;
            /* Depois de marcado inativo, somente um novo MSG_FED_REGISTER
             * pode reativar o Estado. Tentar o endereço antigo aqui pode
             * bloquear o atendimento desse próprio registro durante o
             * reinício do coordenador. */
            if ((repasse->estados_inativos & bit) != 0u)
                continue;
            {
                unsigned int timeout_ms = timeout_restante_repasse_ms(repasse);
                if (timeout_ms == 0u) {
                    if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                        return -1;
                    continue;
                }
                if (conectar_estado_se_necessario(estados, codigo_estado,
                                                   timeout_ms) < 0) {
                    if (atualizar_estado_indisponivel(
                            dados, codigo_estado, 0) < 0)
                        return -1;
                    continue; /* a recuperação continuará quando o Estado registrar */
                }
            }
            if (atualizar_estado_indisponivel(dados, codigo_estado, 1) < 0)
                return -1;

            write_u64(corpo, repasse->ciclo_atual);
            if (send_frame(estado->descritor, MSG_FED_TABLE_REQUEST,
                           corpo, sizeof(corpo)) < 0) {
                desconectar_estado(estado);
                if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                    return -1;
                continue;
            }
            {
                unsigned int timeout_ms = timeout_restante_repasse_ms(repasse);
                recebido = timeout_ms == 0u ? -1 :
                    recv_frame_timeout(estado->descritor, &resposta, timeout_ms);
                if (timeout_ms == 0u)
                    errno = ETIMEDOUT;
            }
            if (recebido != 1 || resposta.type != MSG_STATE_DEBT_TABLE ||
                resposta.length < 8u + DEBT_TABLE_SIZE * 4u + 12u ||
                read_u64(resposta.body) != repasse->ciclo_atual) {
                if (recebido == 1)
                    free_frame(&resposta);
                desconectar_estado(estado);
                if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                    return -1;
                fprintf(stderr,
                        "Federação não obteve o corte completo do Estado %u no ciclo %"
                        PRIu64 ".\n", codigo_estado, repasse->ciclo_atual);
                continue;
            }

            {
                struct diario_repasse_federacao novo = *repasse;
                struct diario_repasse_federacao anterior;
                size_t cursor = 8u + DEBT_TABLE_SIZE * 4u;
                uint32_t quantidade_registros;
                size_t tamanho_esperado;
                unsigned int indice;
                uint8_t vistos[MAX_GLOBAL_MUNICIPALITY_ID + 1u] = {0};

                memset(&novo.pilha_dividas_interestaduais, 0,
                       sizeof(novo.pilha_dividas_interestaduais));
                memset(&novo.pilha_dividas_municipais_recebidas, 0,
                       sizeof(novo.pilha_dividas_municipais_recebidas));
                datasus_debt_stack_init(&novo.debitos_municipais_agrupados);
                if (clonar_pilhas_repasse(&novo, repasse) < 0) {
                    free_frame(&resposta);
                    return -1;
                }
                for (indice = 0u; indice < DEBT_TABLE_SIZE; ++indice) {
                    uint32_t quantidade = read_u32(
                        resposta.body + 8u + indice * 4u);
                    unsigned int devedor = indice / SERVICE_COUNT;
                    enum servico servico =
                        (enum servico)(indice % SERVICE_COUNT);
                    if (quantidade > INT32_MAX ||
                        (devedor == codigo_estado && quantidade != 0u)) {
                        destruir_pilhas_repasse(&novo);
                        free_frame(&resposta);
                        errno = quantidade > INT32_MAX ? ERANGE : EPROTO;
                        return -1;
                    }
                    if (quantidade != 0u && adicionar_divida_interestadual(
                            &novo, (uint8_t)codigo_estado, (uint8_t)devedor,
                            servico, quantidade) < 0) {
                        int erro = errno;
                        destruir_pilhas_repasse(&novo);
                        free_frame(&resposta);
                        errno = erro;
                        return -1;
                    }
                }
                novo.estados[codigo_estado].obrigacoes_municipais[CONSULTA] =
                    read_u32(resposta.body + cursor); cursor += 4u;
                novo.estados[codigo_estado].obrigacoes_municipais[VACINA] =
                    read_u32(resposta.body + cursor); cursor += 4u;
                quantidade_registros = read_u32(resposta.body + cursor);
                cursor += 4u;
                if (quantidade_registros >
                    (MAX_STATES - 1u) * MUNICIPALITIES_PER_STATE) {
                    destruir_pilhas_repasse(&novo);
                    free_frame(&resposta);
                    errno = EPROTO;
                    return -1;
                }
                tamanho_esperado = cursor + (size_t)quantidade_registros * 12u;
                if (tamanho_esperado != resposta.length) {
                    destruir_pilhas_repasse(&novo);
                    free_frame(&resposta);
                    errno = EPROTO;
                    return -1;
                }
                for (indice = 0u; indice < quantidade_registros; ++indice) {
                    const uint8_t *registro = resposta.body + cursor;
                    uint8_t estado_devedor = registro[0];
                    uint16_t municipio_devedor = read_u16(registro + 2u);
                    uint32_t consultas = read_u32(registro + 4u);
                    uint32_t vacinas = read_u32(registro + 8u);
                    if (estado_devedor >= MAX_STATES ||
                        estado_devedor == codigo_estado || registro[1] != 0u ||
                        !datasus_municipality_local_index(estado_devedor,
                            municipio_devedor, NULL) || vistos[municipio_devedor] != 0u ||
                        (consultas == 0u && vacinas == 0u)) {
                        destruir_pilhas_repasse(&novo);
                        free_frame(&resposta);
                        errno = EPROTO;
                        return -1;
                    }
                    vistos[municipio_devedor] = 1u;
                    if (adicionar_divida_municipal_recebida(
                            &novo, (uint8_t)codigo_estado, estado_devedor,
                            municipio_devedor, consultas, vacinas) < 0) {
                        int erro = errno;
                        destruir_pilhas_repasse(&novo);
                        free_frame(&resposta);
                        errno = erro;
                        return -1;
                    }
                    cursor += 12u;
                }
                novo.estados_coletados |= bit;
                novo.etapa_estados[codigo_estado] =
                    ETAPA_ESTADO_RELATORIO_RECEBIDO;
                free_frame(&resposta);
                anterior = *repasse;
                *repasse = novo;
                if (salvar_diario_federacao(dados) < 0) {
                    int erro = errno;
                    destruir_pilhas_repasse(repasse);
                    *repasse = anterior;
                    errno = erro;
                    return -1;
                }
                destruir_pilhas_repasse(&anterior);
            }
            printf("Federação persistiu o corte de dívidas do Estado %u no "
                   "ciclo %" PRIu64 ".\n",
                   codigo_estado, repasse->ciclo_atual);
            fflush(stdout);
        }

        if (repasse->estados_coletados != mascara) {
            if (consumir_prazo_retorno_se_pendentes_inativos(
                    dados, repasse->estados_coletados) < 0)
                return -1;
            errno = EAGAIN;
            fprintf(stderr,
                    "Repasse %" PRIu64 " permanece em coleta: máscara "
                    "coletada 0x%08" PRIx32 " de 0x%08" PRIx32 ".\n",
                    repasse->ciclo_atual, repasse->estados_coletados, mascara);
            return -1;
        }

        /* Uma dívida só pode ser liquidada se o Estado de origem também
         * participou do corte persistido neste ciclo. */
        for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
            unsigned int origem;
            if ((mascara & (UINT32_C(1) << codigo_estado)) == 0u)
                continue;
            for (origem = 0; origem < MAX_STATES; ++origem) {
                if (origem == codigo_estado ||
                    (mascara & (UINT32_C(1) << origem)) != 0u)
                    continue;
                size_t registro_indice;
                int possui_divida = 0;
                for (registro_indice = 0u;
                     registro_indice < repasse->pilha_dividas_interestaduais.size;
                     ++registro_indice) {
                    const struct registro_divida_interestadual *registro =
                        &repasse->pilha_dividas_interestaduais.items[registro_indice];
                    if (registro->estado_credor == codigo_estado &&
                        registro->estado_devedor == origem &&
                        registro->quantidade != 0u) {
                        possui_divida = 1;
                        break;
                    }
                }
                if (possui_divida) {
                    fprintf(stderr,
                            "Repasse adiado: Estado %u tem dívida com Estado "
                            "%u, que não participou do corte.\n",
                            codigo_estado, origem);
                    errno = EHOSTUNREACH;
                    return -1;
                }
            }
        }

        {
            struct diario_repasse_federacao anterior = *repasse;
            repasse->debitos_municipais_agrupados.items = NULL;
            repasse->debitos_municipais_agrupados.size = 0u;
            repasse->debitos_municipais_agrupados.capacity = 0u;
            if (calcular_alocacoes_completas(repasse, mascara) < 0) {
                datasus_debt_stack_destroy(&repasse->debitos_municipais_agrupados);
                *repasse = anterior;
                fprintf(stderr,
                        "Federação rejeitou os relatórios: dívida estadual/municipal "
                        "inconsistente ou saldo fora do intervalo.\n");
                return -1;
            }
            repasse->fase = FASE_REPASSE_DISTRIBUICAO;
            if (salvar_diario_federacao(dados) < 0) {
                int erro = errno;
                datasus_debt_stack_destroy(&repasse->debitos_municipais_agrupados);
                *repasse = anterior;
                errno = erro;
                return -1;
            }
            datasus_debt_stack_destroy(&anterior.debitos_municipais_agrupados);
            printf("Federação persistiu estoque, déficit e débitos municipais "
                   "agrupados do ciclo %" PRIu64 ".\n", repasse->ciclo_atual);
            fflush(stdout);
        }
    }

    if (repasse->fase != FASE_REPASSE_DISTRIBUICAO) {
        errno = EINVAL;
        return -1;
    }

    for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
        uint32_t bit = UINT32_C(1) << codigo_estado;
        struct estado_conectado *estado = &estados[codigo_estado];
        uint8_t corpo[28u + MUNICIPALITIES_PER_STATE * 12u];
        struct frame resposta;
        int recebido;
        uint32_t quantidade_debitos = 0u;
        unsigned int municipio;
        size_t tamanho_corpo;

        if ((mascara & bit) == 0u ||
            (repasse->estados_confirmados & bit) != 0u)
            continue;
        /* Estado inativo aguarda novo registro; não reconectar usando um
         * endpoint obsoleto enquanto o processo está reiniciando. */
        if ((repasse->estados_inativos & bit) != 0u)
            continue;
        {
            unsigned int timeout_ms = timeout_restante_repasse_ms(repasse);
            if (timeout_ms == 0u) {
                if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                    return -1;
                continue;
            }
            if (conectar_estado_se_necessario(estados, codigo_estado,
                                               timeout_ms) < 0) {
                if (atualizar_estado_indisponivel(
                        dados, codigo_estado, 0) < 0)
                    return -1;
                continue;
            }
        }
        if (atualizar_estado_indisponivel(dados, codigo_estado, 1) < 0)
            return -1;

        for (municipio = 0u;
             municipio < repasse->debitos_municipais_agrupados.size;
             ++municipio) {
            const struct datasus_municipal_debt *debito =
                &repasse->debitos_municipais_agrupados.items[municipio];
            if (debito->debtor_state == codigo_estado)
                ++quantidade_debitos;
        }
        if (quantidade_debitos > MUNICIPALITIES_PER_STATE) {
            errno = EOVERFLOW;
            return -1;
        }
        write_u64(corpo, repasse->ciclo_atual);
        write_u32(corpo + 8u, repasse->estados[codigo_estado].cotas[CONSULTA]);
        write_u32(corpo + 12u, repasse->estados[codigo_estado].cotas[VACINA]);
        write_u32(corpo + 16u, repasse->estados[codigo_estado].deficit_estadual[CONSULTA]);
        write_u32(corpo + 20u, repasse->estados[codigo_estado].deficit_estadual[VACINA]);
        write_u32(corpo + 24u, quantidade_debitos);
        tamanho_corpo = 28u;
        for (municipio = 0u;
             municipio < repasse->debitos_municipais_agrupados.size;
             ++municipio) {
            const struct datasus_municipal_debt *debito =
                &repasse->debitos_municipais_agrupados.items[municipio];
            uint8_t *registro;
            if (debito->debtor_state != codigo_estado)
                continue;
            registro = corpo + tamanho_corpo;
            write_u16(registro, debito->debtor_municipality_global);
            write_u16(registro + 2u, 0u);
            write_u32(registro + 4u, debito->quantity[CONSULTA]);
            write_u32(registro + 8u, debito->quantity[VACINA]);
            tamanho_corpo += 12u;
        }
        if (send_frame(estado->descritor, MSG_FED_ALLOCATION,
                       corpo, (uint32_t)tamanho_corpo) < 0) {
            desconectar_estado(estado);
            if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                return -1;
            continue;
        }
        if ((repasse->estados_enviados & bit) == 0u) {
            struct diario_repasse_federacao anterior = *repasse;
            repasse->estados_enviados |= bit;
            repasse->etapa_estados[codigo_estado] =
                ETAPA_ESTADO_COMPENSACAO_ENVIADA;
            if (salvar_diario_federacao(dados) < 0) {
                int erro = errno;
                *repasse = anterior;
                errno = erro;
                return -1;
            }
        }
        {
            unsigned int timeout_ms = timeout_restante_repasse_ms(repasse);
            recebido = timeout_ms == 0u ? -1 :
                recv_frame_timeout(estado->descritor, &resposta, timeout_ms);
            if (timeout_ms == 0u)
                errno = ETIMEDOUT;
        }
        if (recebido != 1 || resposta.type != MSG_STATE_ALLOCATION_ACK ||
            resposta.length != 9u ||
            read_u64(resposta.body) != repasse->ciclo_atual ||
            resposta.body[8] != 1u) {
            if (recebido == 1)
                free_frame(&resposta);
            desconectar_estado(estado);
            if (atualizar_estado_indisponivel(dados, codigo_estado, 0) < 0)
                return -1;
            fprintf(stderr,
                    "Estado %u ainda não confirmou o ciclo %" PRIu64 ".\n",
                    codigo_estado, repasse->ciclo_atual);
            continue;
        }
        free_frame(&resposta);

        {
            struct diario_repasse_federacao anterior = *repasse;
            repasse->estados_confirmados |= bit;
            repasse->estados_enviados |= bit;
            repasse->etapa_estados[codigo_estado] =
                ETAPA_ESTADO_RECEBIMENTO_CONFIRMADO;
            if (salvar_diario_federacao(dados) < 0) {
                int erro = errno;
                *repasse = anterior;
                (void)salvar_diario_federacao(dados);
                errno = erro;
                return -1;
            }
        }
        printf("Repasse concluído para o Estado %u: %" PRIu32
               " consultas e %" PRIu32 " vacinas (ciclo %" PRIu64 ").\n",
               codigo_estado, repasse->estados[codigo_estado].cotas[CONSULTA],
               repasse->estados[codigo_estado].cotas[VACINA], repasse->ciclo_atual);
        fflush(stdout);
        pausa_teste_federacao("DATASUS_TEST_PAUSE_AFTER_STATE_ACKS",
            (unsigned int)__builtin_popcount(repasse->estados_confirmados));
    }

    if (repasse->estados_confirmados != mascara) {
        if (consumir_prazo_retorno_se_pendentes_inativos(
                dados, repasse->estados_confirmados) < 0)
            return -1;
        errno = EAGAIN;
        fprintf(stderr,
                "Repasse %" PRIu64 " permanece pendente: confirmação "
                "0x%08" PRIx32 " de 0x%08" PRIx32 ".\n",
                repasse->ciclo_atual, repasse->estados_confirmados, mascara);
        return -1;
    }

    {
        struct diario_repasse_federacao anterior = *repasse;
        struct diario_repasse_federacao novo = *repasse;
        uint64_t ciclo = repasse->ciclo_atual;
        memset(&novo.pilha_dividas_interestaduais, 0,
               sizeof(novo.pilha_dividas_interestaduais));
        memset(&novo.pilha_dividas_municipais_recebidas, 0,
               sizeof(novo.pilha_dividas_municipais_recebidas));
        datasus_debt_stack_init(&novo.debitos_municipais_agrupados);
        novo.ultimo_ciclo_concluido = ciclo;
        novo.ativo = 0u;
        novo.fase = 0u;
        novo.estados_participantes = 0u;
        novo.estados_coletados = 0u;
        novo.estados_confirmados = 0u;
        novo.estados_inativos = 0u;
        novo.estados_enviados = 0u;
        memset(novo.etapa_estados, 0, sizeof(novo.etapa_estados));
        novo.prazo_retorno_unix = 0u;
        novo.ciclo_atual = 0u;
        memset(novo.dividas_estaduais, 0, sizeof(novo.dividas_estaduais));
        memset(novo.estados, 0, sizeof(novo.estados));
        *repasse = novo;
        if (salvar_diario_federacao(dados) < 0) {
            int erro = errno;
            *repasse = anterior;
            errno = erro;
            return -1;
        }
        destruir_pilhas_repasse(&anterior);
        fprintf(stderr,
                "Repasse: %u Estado(s) responderam; %u confirmaram. "
                "Ciclo %" PRIu64 " finalizado.\\n",
                (unsigned int)__builtin_popcount(mascara),
                (unsigned int)__builtin_popcount(mascara), ciclo);
    }
    return 0;
}

static void processar_comando(char *linha,
                              struct dados_federacao *dados,
                              struct estado_conectado estados[MAX_STATES])
{
    char *cursor = linha;
    while (*cursor == ' ' || *cursor == '\t')
        ++cursor;
    if (strncmp(cursor, "settle", 6u) == 0 &&
        (cursor[6] == '\0' || cursor[6] == '\n' || cursor[6] == '\r' ||
         cursor[6] == ' ' || cursor[6] == '\t')) {
        if (realizar_repasse(dados, estados) < 0)
            fprintf(stderr, "O repasse não foi concluído integralmente.\n");
    } else if (strncmp(cursor, "quit", 4u) == 0 ||
               strncmp(cursor, "sair", 4u) == 0) {
        continuar_executando = 0;
    } else if (*cursor != '\0' && *cursor != '\n') {
        fprintf(stderr, "Comando desconhecido. Use settle ou quit.\n");
    }
}

int main(int quantidade_argumentos, char **argumentos)
{
    const char *endereco_bind = "0.0.0.0";
    unsigned long porta = PORTA_FEDERACAO_PADRAO;
    unsigned long intervalo = INTERVALO_MENSAL_SEGUNDOS;
    const char *diretorio_dados = "data";
    struct dados_federacao dados;
    struct estado_conectado estados[MAX_STATES];
    struct sigaction acao;
    unsigned int indice;
    int servidor;
    int stdin_ativo = 1;
    time_t proximo_repasse;

    for (indice = 0; indice < MAX_STATES; ++indice) {
        estados[indice].endereco[0] = '\0';
        estados[indice].porta = 0u;
        estados[indice].cadastrado = 0;
        estados[indice].descritor = -1;
    }
    for (indice = 1; indice < (unsigned int)quantidade_argumentos; ++indice) {
        if (strcmp(argumentos[indice], "--help") == 0) {
            uso(argumentos[0]);
            return 0;
        } else if (strcmp(argumentos[indice], "--bind") == 0 && indice + 1u < (unsigned int)quantidade_argumentos) {
            endereco_bind = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--port") == 0 && indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], 65535ul, &porta) < 0 || porta == 0ul) {
                uso(argumentos[0]);
                return 2;
            }
        } else if (strcmp(argumentos[indice], "--interval-seconds") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], 31536000ul, &intervalo) < 0) {
                uso(argumentos[0]);
                return 2;
            }
        } else if (strcmp(argumentos[indice], "--data-dir") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            diretorio_dados = argumentos[++indice];
        } else {
            uso(argumentos[0]);
            return 2;
        }
    }

    memset(&dados, 0, sizeof(dados));
    if (!datasus_municipality_configuration_valid()) {
        fprintf(stderr, "Configuração de IDs globais municipais inválida ou duplicada.\n");
        return 2;
    }
    if (carregar_diario_federacao(&dados, diretorio_dados) < 0) {
        perror("Não foi possível carregar o diário persistente da Federação");
        return 1;
    }

    memset(&acao, 0, sizeof(acao));
    acao.sa_handler = sinalizar_encerramento;
    sigemptyset(&acao.sa_mask);
    (void)sigaction(SIGINT, &acao, NULL);
    (void)sigaction(SIGTERM, &acao, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    servidor = tcp_listen(endereco_bind, (uint16_t)porta, MAX_STATES);
    if (servidor < 0) {
        perror("Não foi possível abrir a porta da Federação");
        return 1;
    }
    printf("Federação ouvindo em %s:%lu. Digite settle para antecipar o "
           "repasse; quit encerra.\n", endereco_bind, porta);
    fflush(stdout);

    proximo_repasse = time(NULL) + (time_t)intervalo;
    while (continuar_executando) {
        struct pollfd descritores[2u + MAX_STATES];
        int estados_descritores[2u + MAX_STATES];
        nfds_t quantidade = 0;
        int espera = -1;
        int resultado;
        time_t agora = time(NULL);

        descritores[quantidade].fd = servidor;
        descritores[quantidade].events = POLLIN;
        descritores[quantidade].revents = 0;
        estados_descritores[quantidade++] = -1;

        if (stdin_ativo) {
            descritores[quantidade].fd = STDIN_FILENO;
            descritores[quantidade].events = POLLIN | POLLHUP;
            descritores[quantidade].revents = 0;
            estados_descritores[quantidade++] = -2;
        }
        for (indice = 0; indice < MAX_STATES; ++indice) {
            if (estados[indice].descritor < 0)
                continue;
            descritores[quantidade].fd = estados[indice].descritor;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            estados_descritores[quantidade++] = (int)indice;
        }
        if (intervalo > 0ul) {
            time_t restante = proximo_repasse - agora;
            espera = restante <= 0 ? 0 :
                     (restante > 2147483 ? 2147483000 : (int)(restante * 1000));
        }
        if (dados.repasse.ativo != 0u &&
            dados.repasse.prazo_retorno_unix != 0u) {
            uint64_t agora_u = agora < 0 ? 0u : (uint64_t)agora;
            /* Após vencer, repetir poll(..., 0) monopolizaria o laço caso
             * uma falha de persistência impedisse o consumo do prazo. Uma
             * repetição limitada a 1 s mantém a recuperação sem busy-loop e
             * ainda permite que POLLIN de um novo registro acorde o processo. */
            int espera_prazo = agora_u >= dados.repasse.prazo_retorno_unix ?
                1000 :
                (int)((dados.repasse.prazo_retorno_unix - agora_u) * 1000u);
            if (espera < 0 || espera_prazo < espera)
                espera = espera_prazo;
        }
        resultado = poll(descritores, quantidade, espera);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (dados.repasse.ativo != 0u &&
            dados.repasse.prazo_retorno_unix != 0u &&
            time(NULL) >= (time_t)dados.repasse.prazo_retorno_unix) {
            if (realizar_repasse(&dados, estados) < 0)
                fprintf(stderr,
                    "Ciclo segue pendente após o prazo de retorno; os Estados "
                    "ausentes permanecem inativos até retornar.\n");
        }
        if (intervalo > 0ul && time(NULL) >= proximo_repasse) {
            if (realizar_repasse(&dados, estados) < 0)
                fprintf(stderr, "O repasse automático não foi concluído integralmente.\n");
            /* Mantém a cadência de relógio de 300 s ancorada no início,
             * sem somar o tempo gasto em uma tentativa de repasse ao mês seguinte. */
            do {
                proximo_repasse += (time_t)intervalo;
            } while (proximo_repasse <= time(NULL));
        }
        if (resultado > 0) {
            nfds_t indice;
            for (indice = 0; indice < quantidade; ++indice) {
                if (descritores[indice].revents == 0)
                    continue;
                if (estados_descritores[indice] == -1 &&
                    (descritores[indice].revents & POLLIN) != 0) {
                    (void)cadastrar_estado(servidor, estados, &dados);
                    if (dados.repasse.ativo != 0u)
                        (void)realizar_repasse(&dados, estados);
                    break;
                } else if (estados_descritores[indice] == -2) {
                    char linha[128];
                    if (fgets(linha, sizeof(linha), stdin) == NULL) {
                        stdin_ativo = 0;
                    } else {
                        processar_comando(linha, &dados, estados);
                    }
                    /* O comando pode consumir respostas de descritores que
                     * estavam prontos no mesmo ciclo de poll(). Recria a lista
                     * de descritores antes de processar outros eventos. */
                    break;
                } else if (estados_descritores[indice] >= 0) {
                    unsigned int codigo_estado =
                        (unsigned int)estados_descritores[indice];
                    short eventos = descritores[indice].revents;
                    if ((eventos & (POLLERR | POLLNVAL)) != 0) {
                        fprintf(stderr,
                                "Erro na conexão TCP com o Estado %u.\n",
                                codigo_estado);
                        desconectar_estado(&estados[codigo_estado]);
                    } else if ((eventos & POLLIN) != 0) {
                        struct frame quadro;
                        int recebido = recv_frame(
                            estados[codigo_estado].descritor, &quadro);
                        if (recebido == 0) {
                            fprintf(stderr,
                                    "Estado %u encerrou a conexão TCP.\n",
                                    codigo_estado);
                        } else if (recebido < 0) {
                            fprintf(stderr,
                                    "Falha ao receber dados do Estado %u: %s.\n",
                                    codigo_estado, strerror(errno));
                        } else {
                            fprintf(stderr,
                                    "Quadro inesperado (tipo %u) do Estado %u.\n",
                                    (unsigned int)quadro.type, codigo_estado);
                            free_frame(&quadro);
                        }
                        desconectar_estado(&estados[codigo_estado]);
                    } else if ((eventos & POLLHUP) != 0) {
                        fprintf(stderr,
                                "Estado %u encerrou a conexão TCP.\n",
                                codigo_estado);
                        desconectar_estado(&estados[codigo_estado]);
                    }
                }
            }
        }
    }

    for (indice = 0; indice < MAX_STATES; ++indice)
        desconectar_estado(&estados[indice]);
    close(servidor);
    return 0;
}
