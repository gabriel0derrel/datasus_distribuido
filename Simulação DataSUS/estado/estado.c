#include "model.h"
#include "municipio.h"
#include "persistence.h"
#include "protocol.h"
#include "domain.h"
#include "network.h"
#include "rpc/rpc_service.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORTA_ESTADO_BASE 1800u
#define PORTA_MUNICIPIO_BASE 20000u
#define TAMANHO_ENDERECO 256u
#define TEMPO_ESPERA_REDE 60
#define MARCA_COMPENSACOES UINT32_C(0x434d5031)
#define VERSAO_COMPENSACOES 1u
#define MARCA_ESTADO UINT32_C(0x45535432)
#define VERSAO_ESTADO 6u
#define VERSAO_ESTADO_V5 5u
#define VERSAO_ESTADO_V4 4u
#define VERSAO_ESTADO_V3 3u
#define VERSAO_ESTADO_ANTERIOR 2u
#define VERSAO_ESTADO_V1 1u
#define MARCA_TRANSACOES_ESTADO UINT32_C(0x54585331)
#define VERSAO_TRANSACOES_ESTADO 3u
#define VERSAO_TRANSACOES_ESTADO_V2 2u
#define VERSAO_TRANSACOES_ESTADO_V1 1u
#define MAX_TRANSACOES_ESTADO 1000000u

/* Estruturas atuais conforme §3.1.2 e §3.1.3 do requisito. */
struct compensacoes_municipais {
    uint32_t marca;
    uint32_t versao;
    int64_t dividas_intraestaduais[MUNICIPALITIES_PER_STATE * SERVICE_COUNT];
    int32_t creditos_interestaduais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

/* Layouts antigos de persistência; usados apenas durante migração. */
struct compensacoes_municipais_legado {
    uint32_t marca;
    uint32_t versao;
    int64_t saldo_interno[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t credito_externo[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct corte_mensal {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint16_t municipios_enviados;
    uint16_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
    int32_t debitos_municipais_recebidos[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    int32_t novas_obrigacoes[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    struct datasus_municipal_debt_stack dividas_municipais;
    int32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

/* Snapshot v5: matriz fixa antiga, mantida somente para migração. */
struct corte_mensal_v5 {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint16_t municipios_enviados;
    uint16_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
    uint32_t debitos_municipais_recebidos[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t novas_obrigacoes[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t dividas_municipais[MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct corte_mensal_persistido {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint16_t municipios_enviados;
    uint16_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
    int32_t debitos_municipais_recebidos[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    int32_t novas_obrigacoes[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t quantidade_dividas_municipais;
    int32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct transacao_rpc_estado {
    uint32_t id_operacao;
    uint16_t municipio;
    uint8_t servico;
    uint8_t status;
    uint64_t id_usuario;
    uint64_t ordem_chegada;
    uint32_t resultado;
    uint32_t reservado;
};

struct cabecalho_transacoes_estado {
    uint32_t marca;
    uint32_t versao;
    uint32_t quantidade_historico;
    uint32_t quantidade_fila;
    uint64_t proxima_ordem;
    uint64_t reservado;
};

/* Cabeçalho v1: não possuía seção FIFO independente; migração reconstrói a
 * fila a partir das transações pendentes, ordenadas por ordem_chegada. */
struct cabecalho_transacoes_estado_v1 {
    uint32_t marca;
    uint32_t versao;
    uint32_t quantidade;
    uint32_t reservado;
    uint64_t proxima_ordem;
};

/* Elemento completo da fila FIFO conforme §3.1.8. O histórico é uma
 * estrutura independente e mantém todas as situações da transação. */
struct requisicao_rpc_pendente {
    uint32_t id_operacao;
    uint16_t municipio_solicitante_global;
    uint8_t servico;
    uint8_t estado_origem;
    uint16_t municipio_origem_global;
    uint8_t status;
    uint8_t reservado;
    uint64_t id_usuario;
    uint64_t ordem_chegada;
};

struct dados_estado {
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
    struct datasus_municipal_debt_stack dividas_municipais;
    int32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    struct corte_mensal corte;
    struct transacao_rpc_estado *transacoes; /* histórico integral */
    uint32_t quantidade_transacoes;
    struct requisicao_rpc_pendente *fila_rpc_pendente; /* registros completos em FIFO */
    uint32_t quantidade_fila_rpc;
    size_t capacidade_fila_rpc;
    /* Índice hash por ID; histórico e fila são serializados em seções distintas. */
    uint32_t *indice_hash_transacoes;
    size_t capacidade_indice_transacoes;
    uint64_t proxima_ordem_transacao;
    char caminho_estado[PATH_MAX];
    char caminho_transacoes[PATH_MAX];
    char caminho_dividas_legado[PATH_MAX];
    char caminho_compensacoes_legado[PATH_MAX];
};

/* Layout v4: snapshot anterior; armazenava uma tabela de cotas calculadas. */
struct corte_mensal_v4 {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint16_t municipios_enviados;
    uint16_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t cotas[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t deficit_estadual[SERVICE_COUNT];
    uint32_t debitos_municipais_recebidos[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t novas_obrigacoes[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint32_t dividas_municipais[MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct estado_persistido_v4 {
    uint32_t marca;
    uint32_t versao;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t dividas_municipais[MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    struct corte_mensal_v4 corte;
};

struct estado_persistido {
    uint32_t marca;
    uint32_t versao;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
    uint32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    uint32_t quantidade_dividas_municipais;
    struct corte_mensal_persistido corte;
};

struct estado_persistido_v5 {
    uint32_t marca;
    uint32_t versao;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t dividas_municipais[MAX_MUNICIPALITIES][SERVICE_COUNT];
    uint32_t obrigacoes_municipais[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    struct corte_mensal_v5 corte;
};

/* Layout v3: versão imediatamente anterior, com dívida estadual int32_t. */
struct corte_mensal_v3 {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint32_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t cotas[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct estado_persistido_v3 {
    uint32_t marca;
    uint32_t versao;
    int32_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    struct corte_mensal_v3 corte;
};

/* Layout v2: dívidas e corte ainda armazenados como uint8_t. */
struct corte_mensal_v2 {
    uint32_t ativo;
    uint32_t plano_pronto;
    uint32_t municipios_confirmados;
    uint32_t reservado;
    uint64_t id_ciclo;
    uint8_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint32_t totais[SERVICE_COUNT];
    uint32_t cotas[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct estado_persistido_v2 {
    uint32_t marca;
    uint32_t versao;
    uint8_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
    uint64_t ultimo_ciclo_concluido;
    struct corte_mensal_v2 corte;
};

/* Layout v1 sem o diário de corte mensal. */
struct estado_persistido_v1 {
    uint32_t marca;
    uint32_t versao;
    uint8_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais_legado compensacoes;
    uint64_t ultima_sequencia[MUNICIPALITIES_PER_STATE];
};

static struct dados_estado *estado_rpc_dados;
static uint8_t estado_rpc_id;
static pthread_mutex_t estado_dados_mutex = PTHREAD_MUTEX_INITIALIZER;

struct municipio_local {
    int descritor;
    pid_t pid;
};

struct evento_descritor {
    int type;
    unsigned int indice;
};

enum tipo_evento {
    EVENTO_FEDERACAO = 1,
    EVENTO_MUNICIPIO = 2,
    EVENTO_SERVIDOR = 3
};

static volatile sig_atomic_t continuar_executando = 1;

static void sinalizar_encerramento(int sinal)
{
    (void)sinal;
    continuar_executando = 0;
}

/* Pontos de pausa usados exclusivamente pelos scripts de falha induzida.
 * Sem essas variáveis de ambiente, a execução normal não sofre alteração. */
static void pausa_teste_estado(const char *variavel, unsigned int progresso)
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
            "Uso: %s --id ID --federacao HOST:PORTA [opções]\n"
            "  --port PORTA          porta TCP deste Estado "
            "(padrão: 1800 + ID)\n"
            "  --bind ENDERECO       endereço local (padrão: 0.0.0.0)\n"
            "  --anunciar ENDERECO   endereço informado à Federação "
            "(padrão: 127.0.0.1)\n"
            "  --data-dir DIRETORIO  persistência (padrão: data)\n"
            "  --csv-dir DIRETORIO   CSVs de entrada (padrão: usuarios)\n",
            programa);
}

static int stack_debts_from_matrix(
    struct datasus_municipal_debt_stack *stack,
    const uint32_t *matrix)
{
    unsigned int municipality;
    unsigned int service;
    datasus_debt_stack_init(stack);
    for (municipality = 0u; municipality < MAX_MUNICIPALITIES;
         ++municipality) {
        for (service = 0u; service < SERVICE_COUNT; ++service) {
            if (matrix[municipality * SERVICE_COUNT + service] != 0u) {
                uint8_t debtor_state = (uint8_t)(municipality / MUNICIPALITIES_PER_STATE);
                unsigned int debtor_local = municipality % MUNICIPALITIES_PER_STATE;
                uint16_t global_id = datasus_municipality_global_id(debtor_state, debtor_local);
                if (datasus_debt_stack_add(
                    stack, debtor_state, global_id, (enum servico)service,
                    matrix[municipality * SERVICE_COUNT + service]) < 0) {
                    datasus_debt_stack_destroy(stack);
                    return -1;
                }
            }
        }
    }
    return 0;
}

static int converter_matriz_u32_i32(int32_t *destino,
                                    const uint32_t *origem,
                                    size_t quantidade)
{
    size_t i;
    for (i = 0u; i < quantidade; ++i) {
        if (origem[i] > INT32_MAX) {
            errno = ERANGE;
            return -1;
        }
        destino[i] = (int32_t)origem[i];
    }
    return 0;
}

static int validar_pilha_dividas_estado(
    const struct datasus_municipal_debt_stack *stack)
{
    size_t i;
    if (stack == NULL || (stack->size != 0u && stack->items == NULL) ||
        stack->size > MAX_MUNICIPALITIES) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0u; i < stack->size; ++i) {
        const struct datasus_municipal_debt *item = &stack->items[i];
        if (item->debtor_state >= MAX_STATES ||
            !datasus_municipality_local_index(item->debtor_state,
                item->debtor_municipality_global, NULL) || item->reserved != 0u ||
            (item->quantity[CONSULTA] == 0u &&
             item->quantity[VACINA] == 0u)) {
            errno = EINVAL;
            return -1;
        }
        for (size_t j = 0u; j < i; ++j) {
            if (stack->items[j].debtor_state == item->debtor_state &&
                stack->items[j].debtor_municipality_global ==
                    item->debtor_municipality_global) {
                errno = EINVAL;
                return -1;
            }
        }
    }
    return 0;
}

static void copiar_corte_para_persistencia(
    struct corte_mensal_persistido *destino,
    const struct corte_mensal *origem)
{
    memset(destino, 0, sizeof(*destino));
    destino->ativo = origem->ativo;
    destino->plano_pronto = origem->plano_pronto;
    destino->municipios_enviados = origem->municipios_enviados;
    destino->municipios_confirmados = origem->municipios_confirmados;
    destino->reservado = origem->reservado;
    destino->id_ciclo = origem->id_ciclo;
    memcpy(destino->dividas, origem->dividas, sizeof(destino->dividas));
    destino->compensacoes = origem->compensacoes;
    memcpy(destino->totais, origem->totais, sizeof(destino->totais));
    memcpy(destino->deficit_estadual, origem->deficit_estadual,
           sizeof(destino->deficit_estadual));
    memcpy(destino->debitos_municipais_recebidos,
           origem->debitos_municipais_recebidos,
           sizeof(destino->debitos_municipais_recebidos));
    memcpy(destino->novas_obrigacoes, origem->novas_obrigacoes,
           sizeof(destino->novas_obrigacoes));
    destino->quantidade_dividas_municipais = (uint32_t)
        origem->dividas_municipais.size;
    memcpy(destino->obrigacoes_municipais, origem->obrigacoes_municipais,
           sizeof(destino->obrigacoes_municipais));
}

static void copiar_corte_da_persistencia(
    struct corte_mensal *destino,
    const struct corte_mensal_persistido *origem)
{
    memset(destino, 0, sizeof(*destino));
    destino->ativo = origem->ativo;
    destino->plano_pronto = origem->plano_pronto;
    destino->municipios_enviados = origem->municipios_enviados;
    destino->municipios_confirmados = origem->municipios_confirmados;
    destino->reservado = origem->reservado;
    destino->id_ciclo = origem->id_ciclo;
    memcpy(destino->dividas, origem->dividas, sizeof(destino->dividas));
    destino->compensacoes = origem->compensacoes;
    memcpy(destino->totais, origem->totais, sizeof(destino->totais));
    memcpy(destino->deficit_estadual, origem->deficit_estadual,
           sizeof(destino->deficit_estadual));
    memcpy(destino->debitos_municipais_recebidos,
           origem->debitos_municipais_recebidos,
           sizeof(destino->debitos_municipais_recebidos));
    memcpy(destino->novas_obrigacoes, origem->novas_obrigacoes,
           sizeof(destino->novas_obrigacoes));
    memcpy(destino->obrigacoes_municipais, origem->obrigacoes_municipais,
           sizeof(destino->obrigacoes_municipais));
}

static int converter_compensacoes_municipais(
    struct compensacoes_municipais *destino,
    const struct compensacoes_municipais_legado *origem)
{
    unsigned int municipio;
    unsigned int servico;
    if (origem->marca != MARCA_COMPENSACOES ||
        origem->versao != VERSAO_COMPENSACOES) {
        errno = EINVAL;
        return -1;
    }
    memset(destino, 0, sizeof(*destino));
    destino->marca = origem->marca;
    destino->versao = origem->versao;
    for (municipio = 0u; municipio < MUNICIPALITIES_PER_STATE; ++municipio) {
        for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
            if (origem->credito_externo[municipio][servico] > INT32_MAX) {
                errno = ERANGE;
                return -1;
            }
            destino->dividas_intraestaduais[
                municipio * SERVICE_COUNT + servico] =
                origem->saldo_interno[municipio][servico];
            destino->creditos_interestaduais[municipio][servico] =
                (int32_t)origem->credito_externo[municipio][servico];
        }
    }
    return 0;
}

static int migrar_corte_v5_para_atual(
    struct corte_mensal *destino, const struct corte_mensal_v5 *origem)
{
    memset(destino, 0, sizeof(*destino));
    destino->ativo = origem->ativo;
    destino->plano_pronto = origem->plano_pronto;
    destino->municipios_enviados = origem->municipios_enviados;
    destino->municipios_confirmados = origem->municipios_confirmados;
    destino->reservado = origem->reservado;
    destino->id_ciclo = origem->id_ciclo;
    memcpy(destino->dividas, origem->dividas, sizeof(destino->dividas));
    if (converter_compensacoes_municipais(&destino->compensacoes,
                                          &origem->compensacoes) < 0)
        return -1;
    memcpy(destino->totais, origem->totais, sizeof(destino->totais));
    memcpy(destino->deficit_estadual, origem->deficit_estadual,
           sizeof(destino->deficit_estadual));
    if (converter_matriz_u32_i32(
            &destino->debitos_municipais_recebidos[0][0],
            &origem->debitos_municipais_recebidos[0][0],
            MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0 ||
        converter_matriz_u32_i32(&destino->novas_obrigacoes[0][0],
            &origem->novas_obrigacoes[0][0],
            MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0 ||
        converter_matriz_u32_i32(&destino->obrigacoes_municipais[0][0],
            &origem->obrigacoes_municipais[0][0],
            MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0)
        return -1;
    return stack_debts_from_matrix(&destino->dividas_municipais,
                                    &origem->dividas_municipais[0][0]);
}

static int salvar_dados_estado(const struct dados_estado *dados)
{
    struct estado_persistido persistido;
    uint8_t *buffer;
    size_t bytes_atual;
    size_t bytes_corte;
    size_t tamanho;
    if (dados->dividas_municipais.size > UINT32_MAX ||
        dados->corte.dividas_municipais.size > UINT32_MAX ||
        validar_pilha_dividas_estado(&dados->dividas_municipais) < 0 ||
        validar_pilha_dividas_estado(&dados->corte.dividas_municipais) < 0)
        return -1;
    bytes_atual = dados->dividas_municipais.size *
                  sizeof(*dados->dividas_municipais.items);
    bytes_corte = dados->corte.dividas_municipais.size *
                  sizeof(*dados->corte.dividas_municipais.items);
    if (bytes_atual > SIZE_MAX - sizeof(persistido) ||
        bytes_corte > SIZE_MAX - sizeof(persistido) - bytes_atual) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho = sizeof(persistido) + bytes_atual + bytes_corte;
    buffer = calloc(1u, tamanho);
    if (buffer == NULL)
        return -1;
    memset(&persistido, 0, sizeof(persistido));
    persistido.marca = MARCA_ESTADO;
    persistido.versao = VERSAO_ESTADO;
    memcpy(persistido.dividas, dados->dividas, sizeof(persistido.dividas));
    persistido.compensacoes = dados->compensacoes;
    memcpy(persistido.obrigacoes_municipais, dados->obrigacoes_municipais,
           sizeof(persistido.obrigacoes_municipais));
    memcpy(persistido.ultima_sequencia, dados->ultima_sequencia,
           sizeof(persistido.ultima_sequencia));
    persistido.ultimo_ciclo_concluido = dados->ultimo_ciclo_concluido;
    persistido.quantidade_dividas_municipais =
        (uint32_t)dados->dividas_municipais.size;
    copiar_corte_para_persistencia(&persistido.corte, &dados->corte);
    memcpy(buffer, &persistido, sizeof(persistido));
    if (bytes_atual != 0u)
        memcpy(buffer + sizeof(persistido), dados->dividas_municipais.items,
               bytes_atual);
    if (bytes_corte != 0u)
        memcpy(buffer + sizeof(persistido) + bytes_atual,
               dados->corte.dividas_municipais.items, bytes_corte);
    {
        int resultado = save_file_atomic(dados->caminho_estado, buffer,
                                         tamanho);
        free(buffer);
        return resultado;
    }
}

static int ler_estado_persistido_v6(struct dados_estado *dados)
{
    struct stat info;
    uint8_t *buffer = NULL;
    struct estado_persistido cabecalho;
    struct datasus_municipal_debt_stack atual = {0};
    struct datasus_municipal_debt_stack corte = {0};
    uint32_t prefixo[2];
    size_t bytes_atual;
    size_t bytes_corte;
    size_t esperado;
    size_t lidos = 0u;
    int fd;

    if (stat(dados->caminho_estado, &info) < 0)
        return errno == ENOENT ? 0 : -1;
    fd = open(dados->caminho_estado, O_RDONLY);
    if (fd < 0)
        return -1;
    if (read(fd, prefixo, sizeof(prefixo)) != (ssize_t)sizeof(prefixo)) {
        int erro = errno == 0 ? EIO : errno;
        close(fd);
        errno = erro;
        return -1;
    }
    if (prefixo[0] != MARCA_ESTADO || prefixo[1] != VERSAO_ESTADO) {
        close(fd);
        return 0;
    }
    if (info.st_size < (off_t)sizeof(cabecalho) ||
        (uintmax_t)info.st_size > SIZE_MAX) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    buffer = malloc((size_t)info.st_size);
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
    while (lidos < (size_t)info.st_size) {
        ssize_t n = read(fd, buffer + lidos, (size_t)info.st_size - lidos);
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
    if (cabecalho.quantidade_dividas_municipais > MAX_MUNICIPALITIES ||
        cabecalho.corte.quantidade_dividas_municipais > MAX_MUNICIPALITIES ||
        cabecalho.corte.ativo > 1u || cabecalho.corte.plano_pronto > 1u ||
        (cabecalho.corte.ativo != 0u &&
         (cabecalho.corte.id_ciclo == 0u ||
          cabecalho.corte.id_ciclo <= cabecalho.ultimo_ciclo_concluido ||
          (cabecalho.corte.municipios_enviados &
           (uint16_t)~((UINT16_C(1) << MUNICIPALITIES_PER_STATE) - 1u)) != 0u ||
          (cabecalho.corte.municipios_confirmados &
           (uint16_t)~((UINT16_C(1) << MUNICIPALITIES_PER_STATE) - 1u)) != 0u ||
          (cabecalho.corte.municipios_confirmados &
           (uint16_t)~cabecalho.corte.municipios_enviados) != 0u))) {
        free(buffer);
        errno = EINVAL;
        return -1;
    }
    bytes_atual = (size_t)cabecalho.quantidade_dividas_municipais *
                  sizeof(struct datasus_municipal_debt);
    bytes_corte = (size_t)cabecalho.corte.quantidade_dividas_municipais *
                  sizeof(struct datasus_municipal_debt);
    if (bytes_atual > SIZE_MAX - sizeof(cabecalho) ||
        bytes_corte > SIZE_MAX - sizeof(cabecalho) - bytes_atual) {
        free(buffer);
        errno = EOVERFLOW;
        return -1;
    }
    esperado = sizeof(cabecalho) + bytes_atual + bytes_corte;
    if ((size_t)info.st_size != esperado) {
        free(buffer);
        errno = EINVAL;
        return -1;
    }
    if (bytes_atual != 0u) {
        atual.items = malloc(bytes_atual);
        if (atual.items == NULL) {
            free(buffer);
            return -1;
        }
        memcpy(atual.items, buffer + sizeof(cabecalho), bytes_atual);
        atual.size = atual.capacity = cabecalho.quantidade_dividas_municipais;
    }
    if (bytes_corte != 0u) {
        corte.items = malloc(bytes_corte);
        if (corte.items == NULL) {
            datasus_debt_stack_destroy(&atual);
            free(buffer);
            return -1;
        }
        memcpy(corte.items, buffer + sizeof(cabecalho) + bytes_atual,
               bytes_corte);
        corte.size = corte.capacity =
            cabecalho.corte.quantidade_dividas_municipais;
    }
    free(buffer);
    if (validar_pilha_dividas_estado(&atual) < 0 ||
        validar_pilha_dividas_estado(&corte) < 0) {
        datasus_debt_stack_destroy(&atual);
        datasus_debt_stack_destroy(&corte);
        return -1;
    }

    memcpy(dados->dividas, cabecalho.dividas, sizeof(dados->dividas));
    dados->compensacoes = cabecalho.compensacoes;
    memcpy(dados->obrigacoes_municipais, cabecalho.obrigacoes_municipais,
           sizeof(dados->obrigacoes_municipais));
    memcpy(dados->ultima_sequencia, cabecalho.ultima_sequencia,
           sizeof(dados->ultima_sequencia));
    dados->ultimo_ciclo_concluido = cabecalho.ultimo_ciclo_concluido;
    copiar_corte_da_persistencia(&dados->corte, &cabecalho.corte);
    datasus_debt_stack_destroy(&dados->dividas_municipais);
    datasus_debt_stack_destroy(&dados->corte.dividas_municipais);
    dados->dividas_municipais = atual;
    dados->corte.dividas_municipais = corte;
    return 1;
}

static int carregar_dados_estado(struct dados_estado *dados,
                                 const char *diretorio_dados,
                                 uint8_t codigo_estado)
{
    char diretorio_estado[PATH_MAX];
    struct estado_persistido_v5 persistido_v5;
    int resultado;
    int resultado_v6;

    if (snprintf(diretorio_estado, sizeof(diretorio_estado), "%s/estado_%u",
                 diretorio_dados, (unsigned int)codigo_estado) >=
            (int)sizeof(diretorio_estado) ||
        snprintf(dados->caminho_estado, sizeof(dados->caminho_estado),
                 "%s/estado_persistente.bin", diretorio_estado) >=
            (int)sizeof(dados->caminho_estado) ||
        snprintf(dados->caminho_transacoes, sizeof(dados->caminho_transacoes),
                 "%s/transacoes_rpc.bin", diretorio_estado) >=
            (int)sizeof(dados->caminho_transacoes) ||
        snprintf(dados->caminho_dividas_legado,
                 sizeof(dados->caminho_dividas_legado),
                 "%s/dividas_interestaduais.bin", diretorio_estado) >=
            (int)sizeof(dados->caminho_dividas_legado) ||
        snprintf(dados->caminho_compensacoes_legado,
                 sizeof(dados->caminho_compensacoes_legado),
                 "%s/compensacoes_municipais.bin", diretorio_estado) >=
            (int)sizeof(dados->caminho_compensacoes_legado)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (ensure_directory(diretorio_estado) < 0)
        return -1;

    resultado_v6 = ler_estado_persistido_v6(dados);
    if (resultado_v6 < 0)
        return -1;
    if (resultado_v6 == 1)
        return 0;

    resultado = load_file_exact(dados->caminho_estado, &persistido_v5,
                                sizeof(persistido_v5));
    if (resultado == 1) {
        if (persistido_v5.marca != MARCA_ESTADO ||
            persistido_v5.versao != VERSAO_ESTADO_V5 ||
            persistido_v5.compensacoes.marca != MARCA_COMPENSACOES ||
            persistido_v5.compensacoes.versao != VERSAO_COMPENSACOES ||
            persistido_v5.corte.ativo > 1u ||
            persistido_v5.corte.plano_pronto > 1u ||
            (persistido_v5.corte.ativo != 0u &&
             (persistido_v5.corte.id_ciclo == 0u ||
              persistido_v5.corte.id_ciclo <=
                  persistido_v5.ultimo_ciclo_concluido ||
              (persistido_v5.corte.municipios_enviados &
               (uint16_t)~((UINT16_C(1) << MUNICIPALITIES_PER_STATE) - 1u)) != 0u ||
              (persistido_v5.corte.municipios_confirmados &
               (uint16_t)~((UINT16_C(1) << MUNICIPALITIES_PER_STATE) - 1u)) != 0u ||
              (persistido_v5.corte.municipios_confirmados &
               (uint16_t)~persistido_v5.corte.municipios_enviados) != 0u))) {
            errno = EINVAL;
            return -1;
        }
        memcpy(dados->dividas, persistido_v5.dividas, sizeof(dados->dividas));
        if (converter_compensacoes_municipais(&dados->compensacoes,
                                              &persistido_v5.compensacoes) < 0 ||
            stack_debts_from_matrix(&dados->dividas_municipais,
                                    &persistido_v5.dividas_municipais[0][0]) < 0 ||
            migrar_corte_v5_para_atual(&dados->corte,
                                      &persistido_v5.corte) < 0)
            return -1;
        if (converter_matriz_u32_i32(&dados->obrigacoes_municipais[0][0],
                &persistido_v5.obrigacoes_municipais[0][0],
                MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0)
            return -1;
        memcpy(dados->ultima_sequencia, persistido_v5.ultima_sequencia,
               sizeof(dados->ultima_sequencia));
        dados->ultimo_ciclo_concluido = persistido_v5.ultimo_ciclo_concluido;
        return salvar_dados_estado(dados);
    }

    /* Migração v4: as entradas do plano permanecem persistidas, mas as cotas
     * dos dez Municípios deixam de ser armazenadas. A distribuição as recalcula
     * iterativamente antes de cada envio, conforme a seção 3.1.7 do PDF. */
    if (resultado < 0) {
        struct estado_persistido_v4 antigo_v4;
        int resultado_v4 = load_file_exact(dados->caminho_estado,
                                           &antigo_v4, sizeof(antigo_v4));
        if (resultado_v4 == 1) {
            if (antigo_v4.marca != MARCA_ESTADO ||
                antigo_v4.versao != VERSAO_ESTADO_V4 ||
                antigo_v4.compensacoes.marca != MARCA_COMPENSACOES ||
                antigo_v4.compensacoes.versao != VERSAO_COMPENSACOES ||
                antigo_v4.corte.ativo > 1u ||
                antigo_v4.corte.plano_pronto > 1u) {
                errno = EINVAL;
                return -1;
            }
            memcpy(dados->dividas, antigo_v4.dividas, sizeof(dados->dividas));
            if (converter_compensacoes_municipais(&dados->compensacoes,
                                                  &antigo_v4.compensacoes) < 0 ||
                stack_debts_from_matrix(&dados->dividas_municipais,
                                        &antigo_v4.dividas_municipais[0][0]) < 0)
                return -1;
            if (converter_matriz_u32_i32(&dados->obrigacoes_municipais[0][0],
                    &antigo_v4.obrigacoes_municipais[0][0],
                    MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0)
                return -1;
            memcpy(dados->ultima_sequencia, antigo_v4.ultima_sequencia,
                   sizeof(dados->ultima_sequencia));
            dados->ultimo_ciclo_concluido = antigo_v4.ultimo_ciclo_concluido;
            memset(&dados->corte, 0, sizeof(dados->corte));
            dados->corte.ativo = antigo_v4.corte.ativo;
            dados->corte.plano_pronto = antigo_v4.corte.plano_pronto;
            dados->corte.municipios_enviados = antigo_v4.corte.municipios_enviados;
            dados->corte.municipios_confirmados = antigo_v4.corte.municipios_confirmados;
            dados->corte.reservado = antigo_v4.corte.reservado;
            dados->corte.id_ciclo = antigo_v4.corte.id_ciclo;
            memcpy(dados->corte.dividas, antigo_v4.corte.dividas,
                   sizeof(dados->corte.dividas));
            if (converter_compensacoes_municipais(
                    &dados->corte.compensacoes,
                    &antigo_v4.corte.compensacoes) < 0)
                return -1;
            memcpy(dados->corte.totais, antigo_v4.corte.totais,
                   sizeof(dados->corte.totais));
            memcpy(dados->corte.deficit_estadual,
                   antigo_v4.corte.deficit_estadual,
                   sizeof(dados->corte.deficit_estadual));
            if (converter_matriz_u32_i32(
                    &dados->corte.debitos_municipais_recebidos[0][0],
                    &antigo_v4.corte.debitos_municipais_recebidos[0][0],
                    MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0 ||
                converter_matriz_u32_i32(
                    &dados->corte.novas_obrigacoes[0][0],
                    &antigo_v4.corte.novas_obrigacoes[0][0],
                    MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0)
                return -1;
            if (stack_debts_from_matrix(&dados->corte.dividas_municipais,
                                        &antigo_v4.corte.dividas_municipais[0][0]) < 0)
                return -1;
            if (converter_matriz_u32_i32(
                    &dados->corte.obrigacoes_municipais[0][0],
                    &antigo_v4.corte.obrigacoes_municipais[0][0],
                    MUNICIPALITIES_PER_STATE * SERVICE_COUNT) < 0)
                return -1;
            return salvar_dados_estado(dados);
        }
    }

    /* Migração v3: mantém as dívidas estaduais int32_t, mas ainda não possuía
     * pilha de dívidas municipais, obrigações nem máscaras separadas. */
    if (resultado < 0) {
        struct estado_persistido_v3 antigo_v3;
        int resultado_v3 = load_file_exact(dados->caminho_estado,
                                           &antigo_v3, sizeof(antigo_v3));
        if (resultado_v3 == 1) {
            if (antigo_v3.marca != MARCA_ESTADO ||
                antigo_v3.versao != VERSAO_ESTADO_V3 ||
                antigo_v3.compensacoes.marca != MARCA_COMPENSACOES ||
                antigo_v3.compensacoes.versao != VERSAO_COMPENSACOES ||
                antigo_v3.corte.ativo > 1u ||
                antigo_v3.corte.plano_pronto > 1u) {
                errno = EINVAL;
                return -1;
            }
            memcpy(dados->dividas, antigo_v3.dividas, sizeof(dados->dividas));
            if (converter_compensacoes_municipais(&dados->compensacoes,
                                                  &antigo_v3.compensacoes) < 0)
                return -1;
            memcpy(dados->ultima_sequencia, antigo_v3.ultima_sequencia,
                   sizeof(dados->ultima_sequencia));
            dados->ultimo_ciclo_concluido = antigo_v3.ultimo_ciclo_concluido;
            memset(&dados->corte, 0, sizeof(dados->corte));
            dados->corte.ativo = antigo_v3.corte.ativo;
            dados->corte.plano_pronto = 0u;
            dados->corte.municipios_confirmados =
                (uint16_t)antigo_v3.corte.municipios_confirmados;
            dados->corte.municipios_enviados =
                (uint16_t)antigo_v3.corte.municipios_confirmados;
            dados->corte.reservado = antigo_v3.corte.reservado;
            dados->corte.id_ciclo = antigo_v3.corte.id_ciclo;
            memcpy(dados->corte.dividas, antigo_v3.corte.dividas,
                   sizeof(dados->corte.dividas));
            if (converter_compensacoes_municipais(
                    &dados->corte.compensacoes,
                    &antigo_v3.corte.compensacoes) < 0)
                return -1;
            memcpy(dados->corte.totais, antigo_v3.corte.totais,
                   sizeof(dados->corte.totais));
            if (datasus_debt_stack_clone(&dados->corte.dividas_municipais,
                                         &dados->dividas_municipais) < 0)
                return -1;
            memcpy(dados->corte.obrigacoes_municipais,
                   dados->obrigacoes_municipais,
                   sizeof(dados->corte.obrigacoes_municipais));
            return salvar_dados_estado(dados);
        }
        /* Um tamanho diferente pode ser outra versão persistida. Continue
         * tentando layouts anteriores antes de declarar corrupção. */
    }

    /* Migração do snapshot v2, cujo vetor de dívidas era uint8_t. */
    if (resultado < 0) {
        struct estado_persistido_v2 antigo;
        int resultado_antigo = load_file_exact(dados->caminho_estado,
                                                &antigo, sizeof(antigo));
        if (resultado_antigo == 1) {
            unsigned int i;
            if (antigo.marca != MARCA_ESTADO ||
                antigo.versao != VERSAO_ESTADO_ANTERIOR ||
                antigo.compensacoes.marca != MARCA_COMPENSACOES ||
                antigo.compensacoes.versao != VERSAO_COMPENSACOES ||
                antigo.corte.ativo > 1u || antigo.corte.plano_pronto > 1u) {
                errno = EINVAL;
                return -1;
            }
            for (i = 0u; i < DEBT_TABLE_SIZE; ++i)
                dados->dividas[i] = antigo.dividas[i];
            if (converter_compensacoes_municipais(&dados->compensacoes,
                                                  &antigo.compensacoes) < 0)
                return -1;
            memcpy(dados->ultima_sequencia, antigo.ultima_sequencia,
                   sizeof(dados->ultima_sequencia));
            dados->ultimo_ciclo_concluido = antigo.ultimo_ciclo_concluido;
            memset(&dados->corte, 0, sizeof(dados->corte));
            dados->corte.ativo = antigo.corte.ativo;
            dados->corte.plano_pronto = 0u;
            dados->corte.municipios_confirmados =
                (uint16_t)antigo.corte.municipios_confirmados;
            dados->corte.municipios_enviados =
                (uint16_t)antigo.corte.municipios_confirmados;
            dados->corte.reservado = antigo.corte.reservado;
            dados->corte.id_ciclo = antigo.corte.id_ciclo;
            for (i = 0u; i < DEBT_TABLE_SIZE; ++i)
                dados->corte.dividas[i] = antigo.corte.dividas[i];
            if (converter_compensacoes_municipais(
                    &dados->corte.compensacoes,
                    &antigo.corte.compensacoes) < 0)
                return -1;
            memcpy(dados->corte.totais, antigo.corte.totais,
                   sizeof(dados->corte.totais));
            if (datasus_debt_stack_clone(&dados->corte.dividas_municipais,
                                         &dados->dividas_municipais) < 0)
                return -1;
            memcpy(dados->corte.obrigacoes_municipais,
                   dados->obrigacoes_municipais,
                   sizeof(dados->corte.obrigacoes_municipais));
            return salvar_dados_estado(dados);
        }
        /* Se não era v2, ainda pode ser o layout v1. */

        /* Migração da versão 1 (sem corte persistido). */
        {
            struct estado_persistido_v1 antigo_v1;
            resultado_antigo = load_file_exact(dados->caminho_estado,
                                                &antigo_v1, sizeof(antigo_v1));
            if (resultado_antigo == 1) {
                unsigned int i;
                if (antigo_v1.marca != MARCA_ESTADO ||
                    antigo_v1.versao != VERSAO_ESTADO_V1 ||
                    antigo_v1.compensacoes.marca != MARCA_COMPENSACOES ||
                    antigo_v1.compensacoes.versao != VERSAO_COMPENSACOES) {
                    errno = EINVAL;
                    return -1;
                }
                for (i = 0u; i < DEBT_TABLE_SIZE; ++i)
                    dados->dividas[i] = antigo_v1.dividas[i];
                if (converter_compensacoes_municipais(
                        &dados->compensacoes, &antigo_v1.compensacoes) < 0)
                    return -1;
                memcpy(dados->ultima_sequencia, antigo_v1.ultima_sequencia,
                       sizeof(dados->ultima_sequencia));
                dados->ultimo_ciclo_concluido = 0u;
                memset(&dados->corte, 0, sizeof(dados->corte));
                return salvar_dados_estado(dados);
            }
            if (resultado_antigo < 0)
                return -1;
            return -1;
        }
    }

    /* Migração conservadora dos dois arquivos da versão inicial. */
    {
        uint8_t dividas_legadas[DEBT_TABLE_SIZE];
        unsigned int i;
        memset(dados->dividas, 0, sizeof(dados->dividas));
        resultado = load_file_exact(dados->caminho_dividas_legado,
                                    dividas_legadas, sizeof(dividas_legadas));
        if (resultado < 0)
            return -1;
        if (resultado == 1)
            for (i = 0u; i < DEBT_TABLE_SIZE; ++i)
                dados->dividas[i] = dividas_legadas[i];
    }
    {
        struct compensacoes_municipais_legado legado;
        memset(&legado, 0, sizeof(legado));
        resultado = load_file_exact(dados->caminho_compensacoes_legado,
                                    &legado, sizeof(legado));
        if (resultado < 0)
            return -1;
        if (resultado == 0) {
            dados->compensacoes.marca = MARCA_COMPENSACOES;
            dados->compensacoes.versao = VERSAO_COMPENSACOES;
        } else if (converter_compensacoes_municipais(
                       &dados->compensacoes, &legado) < 0) {
            return -1;
        }
    }
    memset(dados->ultima_sequencia, 0, sizeof(dados->ultima_sequencia));
    dados->ultimo_ciclo_concluido = 0u;
    memset(&dados->corte, 0, sizeof(dados->corte));
    return salvar_dados_estado(dados);
}

static int salvar_transacoes_estado(struct dados_estado *dados)
{
    struct cabecalho_transacoes_estado cabecalho;
    uint8_t *buffer;
    size_t tamanho_historico;
    size_t tamanho_fila;
    size_t tamanho_total;
    int resultado;

    if (dados->quantidade_transacoes > MAX_TRANSACOES_ESTADO ||
        dados->quantidade_fila_rpc > dados->quantidade_transacoes ||
        (dados->quantidade_transacoes != 0u && dados->transacoes == NULL) ||
        (dados->quantidade_fila_rpc != 0u &&
         dados->fila_rpc_pendente == NULL)) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_historico = (size_t)dados->quantidade_transacoes *
                        sizeof(*dados->transacoes);
    tamanho_fila = (size_t)dados->quantidade_fila_rpc *
                   sizeof(*dados->fila_rpc_pendente);
    if (tamanho_historico > SIZE_MAX - sizeof(cabecalho) ||
        tamanho_fila > SIZE_MAX - sizeof(cabecalho) - tamanho_historico) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_total = sizeof(cabecalho) + tamanho_historico + tamanho_fila;
    buffer = malloc(tamanho_total);
    if (buffer == NULL)
        return -1;
    memset(&cabecalho, 0, sizeof(cabecalho));
    cabecalho.marca = MARCA_TRANSACOES_ESTADO;
    cabecalho.versao = VERSAO_TRANSACOES_ESTADO;
    cabecalho.quantidade_historico = dados->quantidade_transacoes;
    cabecalho.quantidade_fila = dados->quantidade_fila_rpc;
    cabecalho.proxima_ordem = dados->proxima_ordem_transacao;
    memcpy(buffer, &cabecalho, sizeof(cabecalho));
    if (tamanho_historico != 0u)
        memcpy(buffer + sizeof(cabecalho), dados->transacoes,
               tamanho_historico);
    if (tamanho_fila != 0u)
        memcpy(buffer + sizeof(cabecalho) + tamanho_historico,
               dados->fila_rpc_pendente, tamanho_fila);
    resultado = save_file_atomic(dados->caminho_transacoes, buffer,
                                 tamanho_total);
    free(buffer);
    return resultado;
}

static int reconstruir_indice_transacoes(struct dados_estado *dados);

static void preencher_item_fila_rpc(
    struct requisicao_rpc_pendente *item,
    const struct transacao_rpc_estado *registro)
{
    memset(item, 0, sizeof(*item));
    item->id_operacao = registro->id_operacao;
    item->municipio_solicitante_global = registro->municipio;
    item->servico = registro->servico;
    item->estado_origem = user_state_id(registro->id_usuario);
    item->municipio_origem_global = user_municipality_id(registro->id_usuario);
    item->status = registro->status;
    item->id_usuario = registro->id_usuario;
    item->ordem_chegada = registro->ordem_chegada;
}

static int carregar_transacoes_estado(struct dados_estado *dados)
{
    struct stat info;
    uint32_t prefixo[2];
    struct transacao_rpc_estado *registros = NULL;
    struct requisicao_rpc_pendente *fila = NULL;
    uint32_t *fila_v2 = NULL;
    uint32_t quantidade_historico = 0u;
    uint32_t quantidade_fila = 0u;
    uint64_t proxima_ordem = 1u;
    uint64_t ultima_ordem = 0u;
    size_t bytes_historico = 0u;
    size_t bytes_fila = 0u;
    size_t tamanho_total = 0u;
    size_t lidos = 0u;
    int fd;
    int legado_v1 = 0;
    int legado_v2 = 0;

    dados->proxima_ordem_transacao = 1u;
    if (stat(dados->caminho_transacoes, &info) < 0) {
        if (errno != ENOENT)
            return -1;
        return salvar_transacoes_estado(dados);
    }
    if (info.st_size < (off_t)sizeof(prefixo)) {
        errno = EINVAL;
        return -1;
    }
    fd = open(dados->caminho_transacoes, O_RDONLY);
    if (fd < 0)
        return -1;
    if (read(fd, prefixo, sizeof(prefixo)) != (ssize_t)sizeof(prefixo)) {
        int erro = errno == 0 ? EIO : errno;
        close(fd);
        errno = erro;
        return -1;
    }
    if (prefixo[0] != MARCA_TRANSACOES_ESTADO) {
        close(fd);
        errno = EINVAL;
        return -1;
    }

    if (prefixo[1] == VERSAO_TRANSACOES_ESTADO_V1) {
        struct cabecalho_transacoes_estado_v1 legado;
        legado_v1 = 1;
        if (lseek(fd, 0, SEEK_SET) < 0 ||
            read(fd, &legado, sizeof(legado)) != (ssize_t)sizeof(legado)) {
            int erro = errno == 0 ? EIO : errno;
            close(fd);
            errno = erro;
            return -1;
        }
        if (legado.quantidade > MAX_TRANSACOES_ESTADO ||
            legado.proxima_ordem == 0u) {
            close(fd);
            errno = EINVAL;
            return -1;
        }
        quantidade_historico = legado.quantidade;
        proxima_ordem = legado.proxima_ordem;
        bytes_historico = (size_t)quantidade_historico * sizeof(*registros);
        if (bytes_historico > SIZE_MAX - sizeof(legado) ||
            (uintmax_t)info.st_size != sizeof(legado) + bytes_historico) {
            close(fd);
            errno = EINVAL;
            return -1;
        }
    } else if (prefixo[1] == VERSAO_TRANSACOES_ESTADO_V2 ||
               prefixo[1] == VERSAO_TRANSACOES_ESTADO) {
        struct cabecalho_transacoes_estado atual;
        legado_v2 = prefixo[1] == VERSAO_TRANSACOES_ESTADO_V2;
        if (lseek(fd, 0, SEEK_SET) < 0 ||
            read(fd, &atual, sizeof(atual)) != (ssize_t)sizeof(atual)) {
            int erro = errno == 0 ? EIO : errno;
            close(fd);
            errno = erro;
            return -1;
        }
        if (atual.quantidade_historico > MAX_TRANSACOES_ESTADO ||
            atual.quantidade_fila > atual.quantidade_historico ||
            atual.proxima_ordem == 0u) {
            close(fd);
            errno = EINVAL;
            return -1;
        }
        quantidade_historico = atual.quantidade_historico;
        quantidade_fila = atual.quantidade_fila;
        proxima_ordem = atual.proxima_ordem;
        bytes_historico = (size_t)quantidade_historico * sizeof(*registros);
        bytes_fila = (size_t)quantidade_fila *
            (legado_v2 ? sizeof(*fila_v2) : sizeof(*fila));
        if (bytes_historico > SIZE_MAX - sizeof(atual) ||
            bytes_fila > SIZE_MAX - sizeof(atual) - bytes_historico) {
            close(fd);
            errno = EOVERFLOW;
            return -1;
        }
        tamanho_total = sizeof(atual) + bytes_historico + bytes_fila;
        if ((uintmax_t)info.st_size != (uintmax_t)tamanho_total) {
            close(fd);
            errno = EINVAL;
            return -1;
        }
    } else {
        close(fd);
        errno = EINVAL;
        return -1;
    }

    if (bytes_historico != 0u) {
        registros = malloc(bytes_historico);
        if (registros == NULL) {
            close(fd);
            return -1;
        }
        lidos = 0u;
        while (lidos < bytes_historico) {
            ssize_t n = read(fd, (uint8_t *)registros + lidos,
                             bytes_historico - lidos);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                int erro = n == 0 ? EIO : errno;
                free(registros);
                close(fd);
                errno = erro;
                return -1;
            }
            lidos += (size_t)n;
        }
    }

    if (!legado_v1 && bytes_fila != 0u) {
        void *destino;
        if (legado_v2) {
            fila_v2 = malloc(bytes_fila);
            destino = fila_v2;
        } else {
            fila = malloc(bytes_fila);
            destino = fila;
        }
        if (destino == NULL) {
            free(registros);
            close(fd);
            return -1;
        }
        lidos = 0u;
        while (lidos < bytes_fila) {
            ssize_t n = read(fd, (uint8_t *)destino + lidos,
                             bytes_fila - lidos);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                int erro = n == 0 ? EIO : errno;
                free(registros);
                free(fila);
                free(fila_v2);
                close(fd);
                errno = erro;
                return -1;
            }
            lidos += (size_t)n;
        }
    }
    if (close(fd) < 0) {
        free(registros);
        free(fila);
        free(fila_v2);
        return -1;
    }

    if (quantidade_historico != 0u && registros == NULL) {
        free(fila);
        free(fila_v2);
        errno = EINVAL;
        return -1;
    }

    for (uint32_t i = 0u; i < quantidade_historico; ++i) {
        if (registros[i].id_operacao == 0u ||
            !datasus_municipality_global_id_valid(registros[i].municipio) ||
            registros[i].servico >= SERVICE_COUNT ||
            registros[i].status < DATASUS_RPC_PENDING ||
            registros[i].status > DATASUS_RPC_REJECTED ||
            datasus_transaction_id_municipality(registros[i].id_operacao) !=
                registros[i].municipio ||
            datasus_transaction_id_sequence(registros[i].id_operacao) == 0u ||
            registros[i].ordem_chegada == 0u ||
            registros[i].ordem_chegada <= ultima_ordem ||
            registros[i].ordem_chegada >= proxima_ordem) {
            free(registros);
            free(fila);
            free(fila_v2);
            errno = EINVAL;
            return -1;
        }
        ultima_ordem = registros[i].ordem_chegada;
        if (legado_v1 && registros[i].status == DATASUS_RPC_PENDING)
            ++quantidade_fila;
    }

    if (legado_v1 || legado_v2) {
        uint32_t pendentes = 0u;
        struct requisicao_rpc_pendente *nova_fila;
        for (uint32_t i = 0u; i < quantidade_historico; ++i)
            if (registros[i].status == DATASUS_RPC_PENDING)
                ++pendentes;
        if (legado_v1)
            quantidade_fila = pendentes;
        else if (pendentes != quantidade_fila) {
            free(registros);
            free(fila_v2);
            errno = EINVAL;
            return -1;
        }
        nova_fila = quantidade_fila != 0u
            ? calloc(quantidade_fila, sizeof(*nova_fila)) : NULL;
        if (quantidade_fila != 0u && nova_fila == NULL) {
            free(registros);
            free(fila_v2);
            return -1;
        }
        if (legado_v1) {
            uint32_t q = 0u;
            for (uint32_t i = 0u; i < quantidade_historico; ++i)
                if (registros[i].status == DATASUS_RPC_PENDING)
                    preencher_item_fila_rpc(&nova_fila[q++], &registros[i]);
        } else {
            for (uint32_t q = 0u; q < quantidade_fila; ++q) {
                uint32_t i;
                for (i = 0u; i < quantidade_historico; ++i)
                    if (registros[i].id_operacao == fila_v2[q])
                        break;
                if (i == quantidade_historico ||
                    registros[i].status != DATASUS_RPC_PENDING) {
                    free(nova_fila);
                    free(registros);
                    free(fila_v2);
                    errno = EINVAL;
                    return -1;
                }
                preencher_item_fila_rpc(&nova_fila[q], &registros[i]);
            }
        }
        free(fila_v2);
        fila_v2 = NULL;
        free(fila);
        fila = nova_fila;
    }

    /* A fila contém somente registros PENDENTES completos, uma vez cada,
     * preservando a ordem de chegada sem depender da posição no histórico. */
    {
        uint32_t pendentes = 0u;
        uint8_t *vistos = quantidade_historico != 0u
            ? calloc(quantidade_historico, sizeof(*vistos)) : NULL;
        if (quantidade_historico != 0u && vistos == NULL) {
            free(registros);
            free(fila);
            return -1;
        }
        for (uint32_t i = 0u; i < quantidade_historico; ++i)
            if (registros[i].status == DATASUS_RPC_PENDING)
                ++pendentes;
        if (pendentes != quantidade_fila) {
            free(vistos);
            free(registros);
            free(fila);
            errno = EINVAL;
            return -1;
        }
        for (uint32_t q = 0u; q < quantidade_fila; ++q) {
            const struct requisicao_rpc_pendente *item = &fila[q];
            uint32_t i;
            for (i = 0u; i < quantidade_historico; ++i)
                if (registros[i].id_operacao == item->id_operacao)
                    break;
            if (i == quantidade_historico || vistos[i] != 0u ||
                registros[i].status != DATASUS_RPC_PENDING ||
                item->municipio_solicitante_global != registros[i].municipio ||
                item->servico != registros[i].servico ||
                item->id_usuario != registros[i].id_usuario ||
                item->ordem_chegada != registros[i].ordem_chegada ||
                item->estado_origem != user_state_id(registros[i].id_usuario) ||
                item->municipio_origem_global !=
                    user_municipality_id(registros[i].id_usuario) ||
                item->estado_origem >= MAX_STATES ||
                !datasus_municipality_local_index(item->estado_origem,
                    item->municipio_origem_global, NULL) ||
                !datasus_municipality_local_index(estado_rpc_id,
                    item->municipio_solicitante_global, NULL) ||
                item->id_operacao == 0u ||
                datasus_transaction_id_municipality(item->id_operacao) !=
                    item->municipio_solicitante_global ||
                datasus_transaction_id_sequence(item->id_operacao) == 0u ||
                item->reservado != 0u ||
                item->status != DATASUS_RPC_PENDING) {
                free(vistos);
                free(registros);
                free(fila);
                errno = EINVAL;
                return -1;
            }
            vistos[i] = 1u;
        }
        free(vistos);
    }

    dados->transacoes = registros;
    dados->quantidade_transacoes = quantidade_historico;
    dados->fila_rpc_pendente = fila;
    dados->quantidade_fila_rpc = quantidade_fila;
    dados->capacidade_fila_rpc = quantidade_fila;
    dados->proxima_ordem_transacao = proxima_ordem;
    if (reconstruir_indice_transacoes(dados) < 0) {
        free(dados->indice_hash_transacoes);
        dados->indice_hash_transacoes = NULL;
        dados->capacidade_indice_transacoes = 0u;
    }
    if ((legado_v1 || legado_v2) && salvar_transacoes_estado(dados) < 0)
        return -1;
    return 0;
}

/* Reconstrói o watermark de sequência a partir do histórico terminal.
 * Isso fecha a janela de recuperação em que a rejeição já foi gravada no
 * diário de transações, mas o snapshot principal ainda não foi atualizado. */
static int reconciliar_sequencias_transacoes(struct dados_estado *dados,
                                              uint8_t codigo_estado)
{
    uint64_t anteriores[MUNICIPALITIES_PER_STATE];
    uint32_t i;
    unsigned int local;
    int alterado = 0;

    if (dados == NULL) {
        errno = EINVAL;
        return -1;
    }
    memcpy(anteriores, dados->ultima_sequencia, sizeof(anteriores));
    for (i = 0u; i < dados->quantidade_transacoes; ++i) {
        const struct transacao_rpc_estado *registro = &dados->transacoes[i];
        uint32_t sequencia;
        uint16_t municipio;

        if (registro->status != DATASUS_RPC_PROCESSED &&
            registro->status != DATASUS_RPC_REJECTED)
            continue;
        municipio = datasus_transaction_id_municipality(registro->id_operacao);
        sequencia = datasus_transaction_id_sequence(registro->id_operacao);
        /* Registros de formatos antigos podem não usar o identificador 13/19.
         * Eles permanecem no histórico, mas não alteram o watermark atual. */
        if (sequencia == 0u || municipio != registro->municipio ||
            !datasus_municipality_local_index(codigo_estado, municipio,
                                               &local))
            continue;
        if ((uint64_t)sequencia > dados->ultima_sequencia[local])
            dados->ultima_sequencia[local] = sequencia;
    }
    alterado = memcmp(anteriores, dados->ultima_sequencia,
                      sizeof(anteriores)) != 0;
    if (alterado && salvar_dados_estado(dados) < 0)
        return -1;
    return 0;
}

static uint32_t hash_id_transacao(uint32_t id_operacao)
{
    id_operacao ^= id_operacao >> 16u;
    id_operacao *= UINT32_C(0x7feb352d);
    id_operacao ^= id_operacao >> 15u;
    id_operacao *= UINT32_C(0x846ca68b);
    id_operacao ^= id_operacao >> 16u;
    return id_operacao;
}

static int inserir_indice_transacao(uint32_t *indice, size_t capacidade,
                                    const struct transacao_rpc_estado *itens,
                                    uint32_t quantidade, uint32_t posicao)
{
    size_t slot;
    size_t tentativas;
    uint32_t chave = itens[posicao].id_operacao;
    slot = (size_t)hash_id_transacao(chave) & (capacidade - 1u);
    for (tentativas = 0u; tentativas < capacidade; ++tentativas) {
        if (indice[slot] == 0u) {
            indice[slot] = posicao + 1u;
            return 0;
        }
        if (indice[slot] <= quantidade &&
            itens[indice[slot] - 1u].id_operacao == chave) {
            errno = EEXIST;
            return -1;
        }
        slot = (slot + 1u) & (capacidade - 1u);
    }
    errno = ENOSPC;
    return -1;
}

static int reconstruir_indice_transacoes(struct dados_estado *dados)
{
    size_t capacidade = 16u;
    uint32_t *indice;
    uint32_t i;
    while (capacidade < (size_t)dados->quantidade_transacoes * 2u) {
        if (capacidade > SIZE_MAX / 2u) {
            errno = EOVERFLOW;
            return -1;
        }
        capacidade *= 2u;
    }
    indice = calloc(capacidade, sizeof(*indice));
    if (indice == NULL)
        return -1;
    for (i = 0u; i < dados->quantidade_transacoes; ++i) {
        if (inserir_indice_transacao(indice, capacidade, dados->transacoes,
                                     dados->quantidade_transacoes, i) < 0) {
            free(indice);
            return -1;
        }
    }
    free(dados->indice_hash_transacoes);
    dados->indice_hash_transacoes = indice;
    dados->capacidade_indice_transacoes = capacidade;
    return 0;
}

static void atualizar_indice_transacoes(struct dados_estado *dados)
{
    if (dados->capacidade_indice_transacoes == 0u ||
        (size_t)dados->quantidade_transacoes * 2u >=
            dados->capacidade_indice_transacoes) {
        if (reconstruir_indice_transacoes(dados) < 0) {
            free(dados->indice_hash_transacoes);
            dados->indice_hash_transacoes = NULL;
            dados->capacidade_indice_transacoes = 0u;
        }
        return;
    }
    if (inserir_indice_transacao(
            dados->indice_hash_transacoes,
            dados->capacidade_indice_transacoes,
            dados->transacoes, dados->quantidade_transacoes,
            dados->quantidade_transacoes - 1u) < 0) {
        free(dados->indice_hash_transacoes);
        dados->indice_hash_transacoes = NULL;
        dados->capacidade_indice_transacoes = 0u;
    }
}

static struct transacao_rpc_estado *localizar_transacao_rpc(
    struct dados_estado *dados, uint32_t id_operacao)
{
    if (id_operacao == 0u)
        return NULL;
    if (dados->indice_hash_transacoes != NULL &&
        dados->capacidade_indice_transacoes != 0u) {
        size_t slot = (size_t)hash_id_transacao(id_operacao) &
                      (dados->capacidade_indice_transacoes - 1u);
        size_t tentativas;
        for (tentativas = 0u;
             tentativas < dados->capacidade_indice_transacoes; ++tentativas) {
            uint32_t armazenado = dados->indice_hash_transacoes[slot];
            if (armazenado == 0u)
                break;
            if (armazenado <= dados->quantidade_transacoes &&
                dados->transacoes[armazenado - 1u].id_operacao == id_operacao)
                return &dados->transacoes[armazenado - 1u];
            slot = (slot + 1u) & (dados->capacidade_indice_transacoes - 1u);
        }
    }
    /* Fallback seguro caso a alocação do índice falhe. */
    for (uint32_t i = 0u; i < dados->quantidade_transacoes; ++i)
        if (dados->transacoes[i].id_operacao == id_operacao)
            return &dados->transacoes[i];
    return NULL;
}

static int reservar_fila_rpc(struct dados_estado *dados, size_t necessario)
{
    size_t capacidade;
    struct requisicao_rpc_pendente *nova;

    if (necessario <= dados->capacidade_fila_rpc)
        return 0;
    capacidade = dados->capacidade_fila_rpc == 0u
        ? 16u : dados->capacidade_fila_rpc;
    while (capacidade < necessario) {
        if (capacidade > SIZE_MAX / 2u ||
            capacidade * 2u > SIZE_MAX / sizeof(*nova)) {
            errno = EOVERFLOW;
            return -1;
        }
        capacidade *= 2u;
    }
    nova = realloc(dados->fila_rpc_pendente,
                   capacidade * sizeof(*nova));
    if (nova == NULL)
        return -1;
    dados->fila_rpc_pendente = nova;
    dados->capacidade_fila_rpc = capacidade;
    return 0;
}

static int enfileirar_transacao_rpc(struct dados_estado *dados,
                                    uint32_t id_operacao,
                                    uint64_t id_usuario,
                                    uint16_t municipio,
                                    uint8_t servico)
{
    struct transacao_rpc_estado *novos;
    struct transacao_rpc_estado *registro;
    struct requisicao_rpc_pendente *item_fila;
    uint32_t quantidade_anterior = dados->quantidade_transacoes;
    uint32_t fila_anterior = dados->quantidade_fila_rpc;
    uint64_t ordem_anterior = dados->proxima_ordem_transacao;

    if (dados->quantidade_transacoes >= MAX_TRANSACOES_ESTADO ||
        dados->proxima_ordem_transacao == UINT64_MAX ||
        dados->quantidade_fila_rpc == UINT32_MAX) {
        errno = ENOSPC;
        return -1;
    }
    if (reservar_fila_rpc(dados,
                          (size_t)dados->quantidade_fila_rpc + 1u) < 0)
        return -1;
    novos = realloc(dados->transacoes,
        ((size_t)dados->quantidade_transacoes + 1u) * sizeof(*novos));
    if (novos == NULL)
        return -1;
    dados->transacoes = novos;
    registro = &dados->transacoes[dados->quantidade_transacoes];
    memset(registro, 0, sizeof(*registro));
    registro->id_operacao = id_operacao;
    registro->municipio = municipio;
    registro->servico = servico;
    registro->status = DATASUS_RPC_PENDING;
    registro->id_usuario = id_usuario;
    registro->ordem_chegada = dados->proxima_ordem_transacao++;

    /* A fila FIFO tem seu próprio registro completo (§3.1.8), separado do
     * histórico integral e indexado (§3.1.9). */
    item_fila = &dados->fila_rpc_pendente[dados->quantidade_fila_rpc++];
    preencher_item_fila_rpc(item_fila, registro);
    ++dados->quantidade_transacoes;
    if (salvar_transacoes_estado(dados) < 0) {
        int erro = errno;
        dados->quantidade_transacoes = quantidade_anterior;
        dados->quantidade_fila_rpc = fila_anterior;
        dados->proxima_ordem_transacao = ordem_anterior;
        errno = erro;
        return -1;
    }
    atualizar_indice_transacoes(dados);
    return 0;
}

static int registrar_na_federacao(const char *endereco_federacao,
                                  uint16_t porta_federacao,
                                  const char *endereco_anunciado,
                                  uint8_t codigo_estado, uint16_t porta_estado)
{
    uint8_t corpo[4u + TAMANHO_ENDERECO];
    size_t tamanho_endereco = strlen(endereco_anunciado);
    struct timeval limite;
    struct frame resposta;
    int descritor;
    int recebido;

    if (tamanho_endereco == 0u || tamanho_endereco >= TAMANHO_ENDERECO) {
        errno = ENAMETOOLONG;
        return -1;
    }
    descritor = tcp_connect(endereco_federacao, porta_federacao);
    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE;
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                     sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                     sizeof(limite));

    corpo[0] = codigo_estado;
    write_u16(corpo + 1, porta_estado);
    corpo[3] = (uint8_t)tamanho_endereco;
    memcpy(corpo + 4, endereco_anunciado, tamanho_endereco);
    if (send_frame(descritor, MSG_FED_REGISTER, corpo,
                      (uint32_t)(4u + tamanho_endereco)) < 0) {
        close(descritor);
        return -1;
    }
    recebido = recv_frame(descritor, &resposta);
    if (recebido != 1 || resposta.type != MSG_FED_REGISTER_ACK ||
        resposta.length != 1u || resposta.body[0] != 1u) {
        if (recebido == 1)
            free_frame(&resposta);
        close(descritor);
        errno = EPROTO;
        return -1;
    }
    free_frame(&resposta);
    close(descritor);
    return 0;
}

static int aceitar_federacao(int servidor, uint8_t codigo_estado)
{
    struct sockaddr_storage origem;
    socklen_t tamanho_origem = sizeof(origem);
    struct frame identificacao;
    uint8_t confirmacao = 0u;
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
    recebido = recv_frame(descritor, &identificacao);
    if (recebido == 1 && identificacao.type == MSG_FED_HELLO &&
        identificacao.length == 1u &&
        identificacao.body[0] == codigo_estado)
        confirmacao = 1u;
    if (recebido == 1)
        free_frame(&identificacao);
    if (send_frame(descritor, MSG_FED_HELLO_ACK,
                      &confirmacao, sizeof(confirmacao)) < 0 ||
        confirmacao == 0u) {
        close(descritor);
        return -1;
    }
    return descritor;
}

static int sinalizar_pronto(int descritor, uint8_t valor);
static int aguardar_sinalizacao(int descritor, uint8_t *valor);

static int iniciar_municipios(struct municipio_local municipios[
                                  MUNICIPALITIES_PER_STATE],
                              uint8_t codigo_estado, int servidor_estado,
                              const char *diretorio_dados,
                              const char *diretorio_csv)
{
    char diretorio_municipios[PATH_MAX];
    unsigned int indice;

    if (snprintf(diretorio_municipios, sizeof(diretorio_municipios),
                 "%s/municipios", diretorio_dados) >=
        (int)sizeof(diretorio_municipios)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (ensure_directory(diretorio_municipios) < 0)
        return -1;

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        int canal_pronto[2];
        uint16_t codigo_municipio =
            datasus_municipality_global_id(codigo_estado, indice);
        uint16_t porta_municipio =
            (uint16_t)(PORTA_MUNICIPIO_BASE + codigo_municipio);
        char caminho_csv[PATH_MAX];
        char caminho_estoque[PATH_MAX];
        pid_t pid;
        unsigned int anterior;
        uint8_t pronto = 0u;
        int resultado_sinal;

        if (snprintf(caminho_csv, sizeof(caminho_csv),
                     "%s/municipio_%u.csv", diretorio_csv,
                     (unsigned int)codigo_municipio) >=
                (int)sizeof(caminho_csv) ||
            snprintf(caminho_estoque, sizeof(caminho_estoque),
                     "%s/municipio_%u.bin", diretorio_municipios,
                     (unsigned int)codigo_municipio) >=
                (int)sizeof(caminho_estoque)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        /* Se um processo municipal sobreviveu à queda do Estado, reutiliza-o.
         * O filho mantém a porta aberta e aguarda uma nova conexão do Estado. */
        municipios[indice].descritor = tcp_connect("127.0.0.1",
                                                    porta_municipio);
        if (municipios[indice].descritor >= 0) {
            municipios[indice].pid = -1;
            printf("Município %u reconectado após recuperação do Estado.\n",
                   (unsigned int)codigo_municipio);
            (void)fflush(stdout);
            continue;
        }
        if (pipe(canal_pronto) < 0)
            return -1;
        /* Não permita que filhos herdem linhas ainda armazenadas no buffer
         * stdout do coordenador: os Municípios sobrevivem à queda do Estado
         * e podem continuar escrevendo no mesmo arquivo de evidências. */
        (void)fflush(stdout);
        (void)fflush(stderr);
        pid = fork();
        if (pid < 0) {
            close(canal_pronto[0]);
            close(canal_pronto[1]);
            return -1;
        }
        if (pid == 0) {
            int servidor_municipio;
            close(canal_pronto[0]);
            close(servidor_estado);
            for (anterior = 0; anterior < indice; ++anterior) {
                if (municipios[anterior].descritor >= 0)
                    close(municipios[anterior].descritor);
            }
            (void)signal(SIGPIPE, SIG_IGN);
            servidor_municipio = tcp_listen(
                "127.0.0.1", porta_municipio, 1);
            pronto = servidor_municipio >= 0 ? 1u : 0u;
            if (sinalizar_pronto(canal_pronto[1], pronto) < 0 ||
                pronto == 0u) {
                if (servidor_municipio >= 0)
                    close(servidor_municipio);
                close(canal_pronto[1]);
                _exit(1);
            }
            close(canal_pronto[1]);
            (void)executar_municipio(servidor_municipio, codigo_estado,
                                     codigo_municipio, caminho_csv,
                                     caminho_estoque);
            close(servidor_municipio);
            _exit(0);
        }
        close(canal_pronto[1]);
        municipios[indice].pid = pid;
        resultado_sinal = aguardar_sinalizacao(canal_pronto[0], &pronto);
        if (resultado_sinal < 0 || pronto == 0u) {
            int erro = resultado_sinal < 0 ? errno : EADDRINUSE;
            close(canal_pronto[0]);
            (void)kill(pid, SIGTERM);
            (void)waitpid(pid, NULL, 0);
            municipios[indice].pid = -1;
            errno = erro;
            return -1;
        }
        close(canal_pronto[0]);
        municipios[indice].descritor =
            tcp_connect("127.0.0.1", porta_municipio);
        if (municipios[indice].descritor < 0) {
            int erro = errno;
            (void)kill(pid, SIGTERM);
            (void)waitpid(pid, NULL, 0);
            municipios[indice].pid = -1;
            errno = erro;
            return -1;
        }
        printf("Município %u RPC em 127.0.0.1:%u.\n",
               (unsigned int)codigo_municipio,
               (unsigned int)porta_municipio);
        (void)fflush(stdout);
    }
    return 0;
}

static int validar_origem(uint64_t id_usuario, uint8_t *estado_origem,
                          uint16_t *municipio_origem)
{
    *estado_origem = user_state_id(id_usuario);
    *municipio_origem = user_municipality_id(id_usuario);
    return datasus_municipality_local_index(*estado_origem,
                                             *municipio_origem, NULL);
}

static int sinalizar_pronto(int descritor, uint8_t valor)
{
    ssize_t escritos;
    do {
        escritos = write(descritor, &valor, sizeof(valor));
    } while (escritos < 0 && errno == EINTR);
    if (escritos == (ssize_t)sizeof(valor))
        return 0;
    if (escritos >= 0)
        errno = EIO;
    return -1;
}

static int aguardar_sinalizacao(int descritor, uint8_t *valor)
{
    ssize_t lidos;
    do {
        lidos = read(descritor, valor, sizeof(*valor));
    } while (lidos < 0 && errno == EINTR);
    if (lidos == (ssize_t)sizeof(*valor))
        return 0;
    if (lidos >= 0)
        errno = EPIPE;
    return -1;
}

static int registrar_atendimento(struct dados_estado *dados,
                                 uint8_t codigo_estado,
                                 uint16_t codigo_municipio_servidor,
                                 uint32_t id_operacao,
                                 uint64_t id_usuario,
                                 enum servico tipo_servico)
{
    uint8_t estado_origem;
    uint16_t municipio_origem;
    uint16_t municipio_id_operacao;
    uint32_t sequencia;
    unsigned int indice_servico = (unsigned int)tipo_servico;
    unsigned int municipio_local_servidor;
    uint64_t sequencia_anterior;
    struct compensacoes_municipais copia_compensacoes;
    struct datasus_municipal_debt_stack copia_dividas_municipais = {0};
    int32_t copia_dividas[DEBT_TABLE_SIZE];

    municipio_id_operacao = datasus_transaction_id_municipality(id_operacao);
    sequencia = datasus_transaction_id_sequence(id_operacao);
    if (id_operacao == 0u || indice_servico >= SERVICE_COUNT ||
        !datasus_municipality_local_index(codigo_estado,
            codigo_municipio_servidor, &municipio_local_servidor) ||
        municipio_id_operacao != codigo_municipio_servidor || sequencia == 0u ||
        !validar_origem(id_usuario, &estado_origem, &municipio_origem)) {
        errno = EINVAL;
        return -1;
    }

    sequencia_anterior = dados->ultima_sequencia[municipio_local_servidor];
    /* Reenvio de uma operação já persistida: responder sucesso sem contabilizar
     * novamente. A sequência por Município exige entrega ordenada da fila. */
    if (sequencia <= sequencia_anterior)
        return 0;
    if (sequencia != sequencia_anterior + 1u) {
        errno = EPROTO;
        return -1;
    }

    copia_compensacoes = dados->compensacoes;
    memcpy(copia_dividas, dados->dividas, sizeof(copia_dividas));
    if (datasus_debt_stack_clone(&copia_dividas_municipais,
                                 &dados->dividas_municipais) < 0)
        return -1;
    if (estado_origem == codigo_estado) {
        /* Atendimento no próprio Município consome estoque, mas não cria
         * crédito/débito intraestadual. Somente outra cidade do mesmo Estado
         * altera o vetor de compensações municipais. */
        if (municipio_origem != codigo_municipio_servidor) {
            unsigned int municipio_local_origem;
            if (!datasus_municipality_local_index(codigo_estado,
                    municipio_origem, &municipio_local_origem)) {
                datasus_debt_stack_destroy(&copia_dividas_municipais);
                errno = EINVAL;
                return -1;
            }
            if (dados->compensacoes.dividas_intraestaduais[
                    municipio_local_servidor * SERVICE_COUNT + indice_servico] ==
                    INT64_MAX ||
                dados->compensacoes.dividas_intraestaduais[
                    municipio_local_origem * SERVICE_COUNT + indice_servico] ==
                    INT64_MIN) {
                datasus_debt_stack_destroy(&copia_dividas_municipais);
                errno = ERANGE;
                return -1;
            }
            ++dados->compensacoes.dividas_intraestaduais[
                  municipio_local_servidor * SERVICE_COUNT + indice_servico];
            --dados->compensacoes.dividas_intraestaduais[
                  municipio_local_origem * SERVICE_COUNT + indice_servico];
        }
    } else {
        unsigned int indice_divida = debt_index(estado_origem, tipo_servico);
        if (dados->dividas[indice_divida] == INT32_MAX ||
            dados->compensacoes.creditos_interestaduais
                    [municipio_local_servidor][indice_servico] == INT32_MAX ||
            datasus_debt_stack_add(&dados->dividas_municipais,
                estado_origem, municipio_origem, tipo_servico, 1u) < 0) {
            int erro = errno == 0 ? ERANGE : errno;
            datasus_debt_stack_destroy(&copia_dividas_municipais);
            errno = erro;
            return -1;
        }
        ++dados->dividas[indice_divida];
        ++dados->compensacoes.creditos_interestaduais
              [municipio_local_servidor][indice_servico];
    }
    dados->ultima_sequencia[municipio_local_servidor] = sequencia;
    if (salvar_dados_estado(dados) == 0) {
        datasus_debt_stack_destroy(&copia_dividas_municipais);
        return 0;
    }

    dados->compensacoes = copia_compensacoes;
    memcpy(dados->dividas, copia_dividas, sizeof(copia_dividas));
    datasus_debt_stack_destroy(&dados->dividas_municipais);
    dados->dividas_municipais = copia_dividas_municipais;
    dados->ultima_sequencia[municipio_local_servidor] = sequencia_anterior;
    (void)salvar_dados_estado(dados);
    return -1;
}

static int atender_municipio(struct dados_estado *dados,
                             uint8_t codigo_estado,
                             uint16_t codigo_municipio,
                             int descritor_municipio,
                             const struct frame *requisicao)
{
    uint8_t confirmacao = 0u;
    if (requisicao->type == MSG_MUNI_SERVICE &&
        requisicao->length == 15u && requisicao->body[12] < SERVICE_COUNT &&
        read_u16(requisicao->body + 13) == codigo_municipio &&
        registrar_atendimento(
            dados, codigo_estado, codigo_municipio,
            read_u32(requisicao->body), read_u64(requisicao->body + 4),
            (enum servico)requisicao->body[12]) == 0) {
        confirmacao = 1u;
    }
    return send_frame(descritor_municipio, MSG_MUNI_SERVICE_ACK,
                         &confirmacao, sizeof(confirmacao));
}

int estado_registrar_rpc(uint32_t id_operacao, uint64_t id_usuario,
                         uint16_t municipio_atendimento,
                         uint8_t tipo_servico)
{
    uint16_t municipio_id_operacao;
    struct transacao_rpc_estado *existente;
    int resultado = DATASUS_RPC_REJECTED;

    if (estado_rpc_dados == NULL || id_operacao == 0u ||
        tipo_servico >= SERVICE_COUNT ||
        !datasus_municipality_local_index(estado_rpc_id,
            municipio_atendimento, NULL))
        return DATASUS_RPC_REJECTED;
    municipio_id_operacao = datasus_transaction_id_municipality(id_operacao);
    if (municipio_id_operacao != municipio_atendimento ||
        datasus_transaction_id_sequence(id_operacao) == 0u)
        return DATASUS_RPC_REJECTED;

    (void)pthread_mutex_lock(&estado_dados_mutex);
    existente = localizar_transacao_rpc(estado_rpc_dados, id_operacao);
    if (existente != NULL) {
        if (existente->municipio == municipio_atendimento &&
            existente->id_usuario == id_usuario &&
            existente->servico == tipo_servico)
            resultado = existente->status;
        else
            resultado = DATASUS_RPC_REJECTED;
    } else if (enfileirar_transacao_rpc(estado_rpc_dados, id_operacao,
                                       id_usuario, municipio_atendimento,
                                       tipo_servico) == 0) {
        /* O ACK inicial é deliberadamente PENDENTE. O worker do processo
         * Estado só consome a fila quando não há compensação mensal ativa. */
        resultado = DATASUS_RPC_PENDING;
    }
    (void)pthread_mutex_unlock(&estado_dados_mutex);
    return resultado;
}

int estado_consultar_rpc(uint32_t id_operacao,
                         uint16_t municipio_atendimento,
                         uint32_t *result_code)
{
    struct transacao_rpc_estado *registro;
    int resultado = DATASUS_RPC_UNKNOWN;
    if (estado_rpc_dados == NULL || result_code == NULL ||
        !datasus_municipality_global_id_valid(municipio_atendimento))
        return DATASUS_RPC_UNKNOWN;
    *result_code = 0u;
    (void)pthread_mutex_lock(&estado_dados_mutex);
    registro = localizar_transacao_rpc(estado_rpc_dados, id_operacao);
    if (registro != NULL && registro->municipio == municipio_atendimento) {
        resultado = registro->status;
        *result_code = registro->resultado;
    }
    (void)pthread_mutex_unlock(&estado_dados_mutex);
    return resultado;
}

static int processar_fila_rpc_pendente(struct dados_estado *dados,
                                       uint8_t codigo_estado)
{
    int processadas = 0;

    (void)pthread_mutex_lock(&estado_dados_mutex);
    if (dados->corte.ativo != 0u) {
        (void)pthread_mutex_unlock(&estado_dados_mutex);
        return 0;
    }

    while (dados->quantidade_fila_rpc != 0u) {
        uint32_t id_operacao = dados->fila_rpc_pendente[0].id_operacao;
        struct transacao_rpc_estado *registro =
            localizar_transacao_rpc(dados, id_operacao);
        struct requisicao_rpc_pendente item_fila_anterior =
            dados->fila_rpc_pendente[0];
        uint8_t status_anterior;
        uint32_t resultado_anterior;
        int novo_status;
        uint32_t motivo_rejeicao = 0u;

        if (registro == NULL || registro->status != DATASUS_RPC_PENDING ||
            dados->fila_rpc_pendente[0].municipio_solicitante_global !=
                registro->municipio ||
            dados->fila_rpc_pendente[0].servico != registro->servico ||
            dados->fila_rpc_pendente[0].id_usuario != registro->id_usuario ||
            dados->fila_rpc_pendente[0].ordem_chegada != registro->ordem_chegada ||
            dados->fila_rpc_pendente[0].estado_origem !=
                user_state_id(registro->id_usuario) ||
            dados->fila_rpc_pendente[0].municipio_origem_global !=
                user_municipality_id(registro->id_usuario) ||
            dados->fila_rpc_pendente[0].status != DATASUS_RPC_PENDING) {
            (void)pthread_mutex_unlock(&estado_dados_mutex);
            errno = EINVAL;
            return -1;
        }
        if (registrar_atendimento(dados, codigo_estado, registro->municipio,
                                  registro->id_operacao, registro->id_usuario,
                                  (enum servico)registro->servico) == 0) {
            novo_status = DATASUS_RPC_PROCESSED;
        } else if (errno == EINVAL || errno == ERANGE) {
            motivo_rejeicao = (uint32_t)errno;
            novo_status = DATASUS_RPC_REJECTED;
        } else {
            /* Não salta a cabeça da fila: a ordem de chegada é preservada. */
            break;
        }

        status_anterior = registro->status;
        resultado_anterior = registro->resultado;
        registro->status = (uint8_t)novo_status;
        registro->resultado = novo_status == DATASUS_RPC_REJECTED
            ? motivo_rejeicao : 0u;

        /* Remoção da cabeça FIFO e atualização do histórico são persistidas
         * atomicamente no mesmo arquivo, em seções independentes. */
        memmove(dados->fila_rpc_pendente,
                dados->fila_rpc_pendente + 1u,
                (size_t)(dados->quantidade_fila_rpc - 1u) *
                    sizeof(*dados->fila_rpc_pendente));
        --dados->quantidade_fila_rpc;
        if (salvar_transacoes_estado(dados) < 0) {
            int erro = errno;
            memmove(dados->fila_rpc_pendente + 1u,
                    dados->fila_rpc_pendente,
                    (size_t)dados->quantidade_fila_rpc *
                        sizeof(*dados->fila_rpc_pendente));
            dados->fila_rpc_pendente[0] = item_fila_anterior;
            ++dados->quantidade_fila_rpc;
            registro->status = status_anterior;
            registro->resultado = resultado_anterior;
            (void)salvar_transacoes_estado(dados);
            (void)pthread_mutex_unlock(&estado_dados_mutex);
            errno = erro;
            return -1;
        }
        if (novo_status == DATASUS_RPC_REJECTED) {
            unsigned int municipio_local;
            uint32_t sequencia = datasus_transaction_id_sequence(id_operacao);
            if (!datasus_municipality_local_index(
                    codigo_estado, registro->municipio, &municipio_local) ||
                sequencia == 0u ||
                (uint64_t)sequencia >
                    dados->ultima_sequencia[municipio_local] + 1u) {
                (void)pthread_mutex_unlock(&estado_dados_mutex);
                errno = EPROTO;
                return -1;
            }
            if ((uint64_t)sequencia >
                dados->ultima_sequencia[municipio_local]) {
                /* A rejeição já está durável no histórico/FIFO. Avançar agora
                 * permite a próxima operação do Município; se o snapshot
                 * falhar, a inicialização reconstrói o watermark do histórico. */
                dados->ultima_sequencia[municipio_local] = sequencia;
                if (salvar_dados_estado(dados) < 0) {
                    (void)pthread_mutex_unlock(&estado_dados_mutex);
                    return -1;
                }
            }
        } else {
            ++processadas;
        }
    }

    (void)pthread_mutex_unlock(&estado_dados_mutex);
    return processadas;
}

static int subtrair_saldo(int64_t atual, int64_t anterior, int64_t *resultado)
{
    if ((anterior > 0 && atual < INT64_MIN + anterior) ||
        (anterior < 0 && atual > INT64_MAX + anterior)) {
        errno = ERANGE;
        return -1;
    }
    *resultado = atual - anterior;
    return 0;
}

static int adicionar_saldo_verificado(int64_t atual, int64_t parcela,
                                      int64_t *resultado)
{
    if ((parcela > 0 && atual > INT64_MAX - parcela) ||
        (parcela < 0 && atual < INT64_MIN - parcela)) {
        errno = ERANGE;
        return -1;
    }
    *resultado = atual + parcela;
    return 0;
}

static int calcular_saldo_municipal(const struct corte_mensal *corte,
                                    unsigned int municipio,
                                    unsigned int servico,
                                    int64_t *saldo)
{
    int64_t valor = 50;
    int32_t credito;
    if (corte == NULL || saldo == NULL ||
        municipio >= MUNICIPALITIES_PER_STATE || servico >= SERVICE_COUNT) {
        errno = EINVAL;
        return -1;
    }
    credito = corte->compensacoes.creditos_interestaduais[municipio][servico];
    if (credito < 0 ||
        adicionar_saldo_verificado(valor,
            corte->compensacoes.dividas_intraestaduais[
                municipio * SERVICE_COUNT + servico], &valor) < 0 ||
        adicionar_saldo_verificado(valor, (int64_t)credito, &valor) < 0 ||
        corte->debitos_municipais_recebidos[municipio][servico] < 0 ||
        corte->obrigacoes_municipais[municipio][servico] < 0 ||
        subtrair_saldo(valor,
            (int64_t)corte->debitos_municipais_recebidos[municipio][servico],
            &valor) < 0 ||
        subtrair_saldo(valor,
            (int64_t)corte->obrigacoes_municipais[municipio][servico],
            &valor) < 0)
        return -1;
    *saldo = valor;
    return 0;
}

/* Primeira passagem: calcula um Município/serviço por vez e conserva apenas
 * as novas obrigações e os totais necessários à conferência contábil. */
static int preparar_cotas(struct corte_mensal *corte,
                           uint8_t codigo_estado,
                           const uint32_t totais[SERVICE_COUNT])
{
    uint64_t soma_disponivel[SERVICE_COUNT] = {0u, 0u};
    uint64_t soma_obrigacoes[SERVICE_COUNT] = {0u, 0u};
    unsigned int municipio;
    unsigned int servico;
    (void)codigo_estado;

    for (municipio = 0u; municipio < MUNICIPALITIES_PER_STATE; ++municipio) {
        for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
            int64_t saldo;
            uint64_t disponivel;
            uint64_t obrigacao;
            if (calcular_saldo_municipal(corte, municipio, servico,
                                         &saldo) < 0)
                return -1;
            disponivel = saldo > 0 ? (uint64_t)saldo : 0u;
            obrigacao = saldo < 0 ? (uint64_t)(-(saldo + 1)) + 1u : 0u;
            if (disponivel > UINT32_MAX || obrigacao > INT32_MAX ||
                UINT64_MAX - soma_disponivel[servico] < disponivel ||
                UINT64_MAX - soma_obrigacoes[servico] < obrigacao) {
                errno = ERANGE;
                return -1;
            }
            corte->novas_obrigacoes[municipio][servico] =
                (uint32_t)obrigacao;
            soma_disponivel[servico] += disponivel;
            soma_obrigacoes[servico] += obrigacao;
        }
    }

    for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
        int64_t resultado_municipal;
        int64_t resultado_estadual;
        if (soma_disponivel[servico] > INT64_MAX ||
            soma_obrigacoes[servico] > INT64_MAX ||
            subtrair_saldo((int64_t)soma_disponivel[servico],
                          (int64_t)soma_obrigacoes[servico],
                          &resultado_municipal) < 0 ||
            subtrair_saldo((int64_t)totais[servico],
                          (int64_t)corte->deficit_estadual[servico],
                          &resultado_estadual) < 0 ||
            resultado_municipal != resultado_estadual) {
            errno = EPROTO;
            return -1;
        }
    }
    memcpy(corte->totais, totais, sizeof(corte->totais));
    corte->plano_pronto = 1u;
    return 0;
}

static int persistir_plano_cotas(struct dados_estado *dados,
                                  uint8_t codigo_estado,
                                  const uint32_t totais[SERVICE_COUNT])
{
    struct corte_mensal *corte = &dados->corte;
    if (corte->ativo == 0u || corte->id_ciclo == 0u || totais == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (corte->plano_pronto == 0u) {
        struct corte_mensal anterior = *corte;
        if (preparar_cotas(corte, codigo_estado, totais) < 0)
            return -1;
        if (salvar_dados_estado(dados) < 0) {
            int erro = errno;
            *corte = anterior;
            errno = erro;
            return -1;
        }
        printf("Estado %u persistiu o plano contábil do ciclo %" PRIu64 ".\n",
               (unsigned int)codigo_estado, corte->id_ciclo);
        fflush(stdout);
        pausa_teste_estado("DATASUS_TEST_PAUSE_AFTER_PLAN", 1u);
    } else if (corte->totais[CONSULTA] != totais[CONSULTA] ||
               corte->totais[VACINA] != totais[VACINA]) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

static int concluir_corte_mensal(struct dados_estado *dados)
{
    struct dados_estado copia = *dados;
    struct datasus_municipal_debt_stack dividas_trabalho = {0};
    struct datasus_municipal_debt_stack corte_trabalho = {0};
    struct datasus_municipal_debt_stack corte_finalizado;
    unsigned int indice_divida;
    unsigned int indice_municipio;
    unsigned int tipo_servico;
    uint64_t ciclo = dados->corte.id_ciclo;

    if (datasus_debt_stack_clone(&dividas_trabalho,
                                 &dados->dividas_municipais) < 0 ||
        datasus_debt_stack_clone(&corte_trabalho,
                                 &dados->corte.dividas_municipais) < 0) {
        datasus_debt_stack_destroy(&dividas_trabalho);
        datasus_debt_stack_destroy(&corte_trabalho);
        return -1;
    }
    /* Trabalha em cópias: em qualquer falha, o estado persistido em memória
     * antes da operação continua intacto e pode ser restaurado sem aliasing. */
    dados->dividas_municipais = dividas_trabalho;
    dados->corte.dividas_municipais = corte_trabalho;

    for (indice_divida = 0u; indice_divida < DEBT_TABLE_SIZE;
         ++indice_divida) {
        if (dados->dividas[indice_divida] < dados->corte.dividas[indice_divida]) {
            datasus_debt_stack_destroy(&dados->dividas_municipais);
            datasus_debt_stack_destroy(&dados->corte.dividas_municipais);
            *dados = copia;
            errno = ERANGE;
            return -1;
        }
        dados->dividas[indice_divida] -= dados->corte.dividas[indice_divida];
    }

    for (size_t i = 0u; i < dados->corte.dividas_municipais.size; ++i) {
        const struct datasus_municipal_debt *item =
            &dados->corte.dividas_municipais.items[i];
        for (tipo_servico = 0u; tipo_servico < SERVICE_COUNT; ++tipo_servico) {
            uint32_t quantidade = item->quantity[tipo_servico];
            if (quantidade != 0u && datasus_debt_stack_subtract(
                    &dados->dividas_municipais, item->debtor_state,
                    item->debtor_municipality_global,
                    (enum servico)tipo_servico, quantidade) < 0) {
                datasus_debt_stack_destroy(&dados->dividas_municipais);
                datasus_debt_stack_destroy(&dados->corte.dividas_municipais);
                *dados = copia;
                errno = ERANGE;
                return -1;
            }
        }
    }

    for (indice_municipio = 0u;
         indice_municipio < MUNICIPALITIES_PER_STATE;
         ++indice_municipio) {
        for (tipo_servico = 0u; tipo_servico < SERVICE_COUNT; ++tipo_servico) {
            size_t indice_intra = indice_municipio * SERVICE_COUNT +
                                  tipo_servico;
            int64_t saldo_atual = dados->compensacoes
                .dividas_intraestaduais[indice_intra];
            int64_t saldo_anterior = dados->corte.compensacoes
                .dividas_intraestaduais[indice_intra];
            int32_t credito_atual = dados->compensacoes
                .creditos_interestaduais[indice_municipio][tipo_servico];
            int32_t credito_anterior = dados->corte.compensacoes
                .creditos_interestaduais[indice_municipio][tipo_servico];
            int64_t saldo_novo;

            if (credito_atual < 0 || credito_anterior < 0 ||
                credito_atual < credito_anterior ||
                subtrair_saldo(saldo_atual, saldo_anterior, &saldo_novo) < 0) {
                datasus_debt_stack_destroy(&dados->dividas_municipais);
                datasus_debt_stack_destroy(&dados->corte.dividas_municipais);
                *dados = copia;
                errno = ERANGE;
                return -1;
            }
            dados->compensacoes.dividas_intraestaduais[indice_intra] =
                saldo_novo;
            dados->compensacoes.creditos_interestaduais
                [indice_municipio][tipo_servico] =
                credito_atual - credito_anterior;
        }
    }

    memcpy(dados->obrigacoes_municipais, dados->corte.novas_obrigacoes,
           sizeof(dados->obrigacoes_municipais));
    dados->ultimo_ciclo_concluido = ciclo;
    corte_finalizado = dados->corte.dividas_municipais;
    memset(&dados->corte, 0, sizeof(dados->corte));
    if (salvar_dados_estado(dados) < 0) {
        int erro = errno;
        /* O corte de trabalho também é liberado antes da restauração; o
         * snapshot anterior mantém os ponteiros originais. */
        datasus_debt_stack_destroy(&dados->dividas_municipais);
        datasus_debt_stack_destroy(&corte_finalizado);
        *dados = copia;
        (void)salvar_dados_estado(dados);
        errno = erro;
        return -1;
    }

    datasus_debt_stack_destroy(&copia.dividas_municipais);
    datasus_debt_stack_destroy(&copia.corte.dividas_municipais);
    datasus_debt_stack_destroy(&corte_finalizado);
    printf("Estado concluiu duravelmente o ciclo de repasse %" PRIu64 ".\n",
           ciclo);
    fflush(stdout);
    return 0;
}

static int distribuir_cotas(struct dados_estado *dados,
                            uint8_t codigo_estado,
                            const uint32_t totais[SERVICE_COUNT])
{
    struct corte_mensal *corte = &dados->corte;
    uint16_t mascara_completa =
        (uint16_t)((UINT16_C(1) << MUNICIPALITIES_PER_STATE) - 1u);
    unsigned int indice;

    if (corte->ativo == 0u || corte->id_ciclo == 0u) {
        errno = EINVAL;
        return -1;
    }

    if (persistir_plano_cotas(dados, codigo_estado, totais) < 0)
        return -1;

    for (indice = 0u; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        uint16_t bit = (uint16_t)(UINT16_C(1) << indice);
        uint16_t codigo_municipio =
            datasus_municipality_global_id(codigo_estado, indice);
        struct corte_mensal anterior;

        if ((corte->municipios_confirmados & bit) != 0u)
            continue;

        if ((corte->municipios_enviados & bit) == 0u) {
            anterior = *corte;
            corte->municipios_enviados |= bit;
            if (salvar_dados_estado(dados) < 0) {
                int erro = errno;
                *corte = anterior;
                errno = erro;
                return -1;
            }
        }

        {
            uint32_t estoque[SERVICE_COUNT];
            uint32_t obrigacoes[SERVICE_COUNT];
            unsigned int servico;
            for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                int64_t saldo;
                uint64_t obrigacao;
                if (calcular_saldo_municipal(corte, indice, servico,
                                             &saldo) < 0)
                    return -1;
                obrigacao = saldo < 0 ? (uint64_t)(-(saldo + 1)) + 1u : 0u;
                if (saldo > UINT32_MAX || obrigacao > INT32_MAX ||
                    (int32_t)obrigacao !=
                        corte->novas_obrigacoes[indice][servico]) {
                    errno = EPROTO;
                    return -1;
                }
                estoque[servico] = saldo > 0 ? (uint32_t)saldo : 0u;
                obrigacoes[servico] = (uint32_t)obrigacao;
            }
            if (rpc_set_municipality_allocation(
                    corte->id_ciclo, codigo_municipio, "127.0.0.1",
                    estoque[CONSULTA], estoque[VACINA],
                    obrigacoes[CONSULTA], obrigacoes[VACINA]) != 1) {
                fprintf(stderr,
                        "Estado %u ainda não recebeu confirmação do Município %u "
                        "no ciclo %" PRIu64 ".\n",
                        (unsigned int)codigo_estado, (unsigned int)codigo_municipio,
                        corte->id_ciclo);
                continue;
            }
        }

        pausa_teste_estado(
            "DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_RPC_BEFORE_ACK",
            indice + 1u);

        anterior = *corte;
        corte->municipios_confirmados |= bit;
        if (salvar_dados_estado(dados) < 0) {
            int erro = errno;
            *corte = anterior;
            (void)salvar_dados_estado(dados);
            errno = erro;
            return -1;
        }
        printf("Estado %u confirmou Município %u no ciclo %" PRIu64
               " (%u/%u).\n",
               (unsigned int)codigo_estado, (unsigned int)codigo_municipio,
               corte->id_ciclo,
               (unsigned int)__builtin_popcount((unsigned int)corte->municipios_confirmados),
               MUNICIPALITIES_PER_STATE);
        fflush(stdout);
        pausa_teste_estado("DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_ACKS",
            (unsigned int)__builtin_popcount((unsigned int)corte->municipios_confirmados));
    }

    if (corte->municipios_enviados != mascara_completa ||
        corte->municipios_confirmados != mascara_completa) {
        errno = EAGAIN;
        return -1;
    }
    return concluir_corte_mensal(dados);
}

static int atender_federacao(struct dados_estado *dados,
                             uint8_t codigo_estado,
                             int descritor_federacao,
                             const struct frame *requisicao)
{
    if (requisicao->type == MSG_FED_TABLE_REQUEST &&
        requisicao->length == 8u) {
        uint64_t ciclo = read_u64(requisicao->body);
        uint32_t obrigacoes[SERVICE_COUNT] = {0u, 0u};
        uint32_t quantidade_dividas = 0u;
        size_t tamanho;
        uint8_t *resposta;
        unsigned int indice_divida;
        unsigned int municipio;
        unsigned int servico;
        size_t indice_pilha;
        size_t cursor;

        if (ciclo == 0u || ciclo <= dados->ultimo_ciclo_concluido) {
            errno = ESTALE;
            return -1;
        }
        if (dados->corte.ativo != 0u) {
            if (dados->corte.id_ciclo != ciclo) {
                errno = EBUSY;
                return -1;
            }
        } else {
            struct corte_mensal anterior = dados->corte;
            memset(&dados->corte, 0, sizeof(dados->corte));
            dados->corte.ativo = 1u;
            dados->corte.id_ciclo = ciclo;
            memcpy(dados->corte.dividas, dados->dividas,
                   sizeof(dados->corte.dividas));
            dados->corte.compensacoes = dados->compensacoes;
            if (datasus_debt_stack_clone(&dados->corte.dividas_municipais,
                                         &dados->dividas_municipais) < 0) {
                int erro = errno;
                dados->corte = anterior;
                errno = erro;
                return -1;
            }
            memcpy(dados->corte.obrigacoes_municipais,
                   dados->obrigacoes_municipais,
                   sizeof(dados->corte.obrigacoes_municipais));
            if (salvar_dados_estado(dados) < 0) {
                int erro = errno;
                datasus_debt_stack_destroy(
                    &dados->corte.dividas_municipais);
                dados->corte = anterior;
                errno = erro;
                return -1;
            }
        }

        for (indice_pilha = 0u;
             indice_pilha < dados->corte.dividas_municipais.size;
             ++indice_pilha) {
            const struct datasus_municipal_debt *item =
                &dados->corte.dividas_municipais.items[indice_pilha];
            if (item->debtor_state != codigo_estado &&
                (item->quantity[CONSULTA] != 0u ||
                 item->quantity[VACINA] != 0u))
                ++quantidade_dividas;
        }
        if (quantidade_dividas >
            (MAX_FRAME_BODY_SIZE - 8u - DEBT_TABLE_SIZE * 4u - 12u) / 12u) {
            errno = EMSGSIZE;
            return -1;
        }
        for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
            uint64_t total = 0u;
            for (municipio = 0u; municipio < MUNICIPALITIES_PER_STATE;
                 ++municipio) {
                int32_t obrigacao =
                    dados->corte.obrigacoes_municipais[municipio][servico];
                if (obrigacao < 0) {
                    errno = EPROTO;
                    return -1;
                }
                total += (uint32_t)obrigacao;
            }
            if (total > UINT32_MAX) {
                errno = ERANGE;
                return -1;
            }
            obrigacoes[servico] = (uint32_t)total;
        }
        tamanho = 8u + DEBT_TABLE_SIZE * 4u + 8u + 4u +
                  (size_t)quantidade_dividas * 12u;
        resposta = calloc(1u, tamanho);
        if (resposta == NULL)
            return -1;
        write_u64(resposta, ciclo);
        for (indice_divida = 0u; indice_divida < DEBT_TABLE_SIZE;
             ++indice_divida) {
            if (dados->corte.dividas[indice_divida] < 0) {
                free(resposta);
                errno = EPROTO;
                return -1;
            }
            write_u32(resposta + 8u + indice_divida * 4u,
                      (uint32_t)dados->corte.dividas[indice_divida]);
        }
        cursor = 8u + DEBT_TABLE_SIZE * 4u;
        write_u32(resposta + cursor, obrigacoes[CONSULTA]); cursor += 4u;
        write_u32(resposta + cursor, obrigacoes[VACINA]); cursor += 4u;
        write_u32(resposta + cursor, quantidade_dividas); cursor += 4u;
        for (indice_pilha = 0u;
             indice_pilha < dados->corte.dividas_municipais.size;
             ++indice_pilha) {
            const struct datasus_municipal_debt *item =
                &dados->corte.dividas_municipais.items[indice_pilha];
            uint8_t *registro;
            if (item->debtor_state == codigo_estado ||
                (item->quantity[CONSULTA] == 0u &&
                 item->quantity[VACINA] == 0u))
                continue;
            registro = resposta + cursor;
            registro[0] = item->debtor_state;
            registro[1] = 0u;
            write_u16(registro + 2u, item->debtor_municipality_global);
            write_u32(registro + 4u, item->quantity[CONSULTA]);
            write_u32(registro + 8u, item->quantity[VACINA]);
            cursor += 12u;
        }
        {
            int resultado = send_frame(descritor_federacao,
                                       MSG_STATE_DEBT_TABLE,
                                       resposta, (uint32_t)tamanho);
            free(resposta);
            return resultado;
        }
    }

    if (requisicao->type == MSG_FED_ALLOCATION &&
        requisicao->length >= 28u) {
        uint64_t ciclo = read_u64(requisicao->body);
        uint32_t cotas[SERVICE_COUNT];
        uint32_t deficit[SERVICE_COUNT];
        uint32_t quantidade = read_u32(requisicao->body + 24u);
        uint32_t debitos[MUNICIPALITIES_PER_STATE][SERVICE_COUNT] = {{0u}};
        uint8_t resposta[9];
        uint8_t confirmacao = 0u;
        size_t esperado;
        uint32_t i;

        if (quantidade > MUNICIPALITIES_PER_STATE) {
            errno = EPROTO;
            return -1;
        }
        esperado = 28u + (size_t)quantidade * 12u;
        if (requisicao->length != esperado) {
            errno = EPROTO;
            return -1;
        }
        cotas[CONSULTA] = read_u32(requisicao->body + 8u);
        cotas[VACINA] = read_u32(requisicao->body + 12u);
        deficit[CONSULTA] = read_u32(requisicao->body + 16u);
        deficit[VACINA] = read_u32(requisicao->body + 20u);
        for (i = 0u; i < quantidade; ++i) {
            const uint8_t *registro = requisicao->body + 28u + (size_t)i * 12u;
            uint16_t municipio = read_u16(registro);
            unsigned int local;
            if (!datasus_municipality_local_index(codigo_estado,
                    municipio, &local) ||
                registro[2] != 0u || registro[3] != 0u) {
                errno = EPROTO;
                return -1;
            }

            if (debitos[local][CONSULTA] != 0u ||
                debitos[local][VACINA] != 0u) {
                errno = EPROTO;
                return -1;
            }
            debitos[local][CONSULTA] = read_u32(registro + 4u);
            debitos[local][VACINA] = read_u32(registro + 8u);
            if (debitos[local][CONSULTA] == 0u &&
                debitos[local][VACINA] == 0u) {
                errno = EPROTO;
                return -1;
            }
        }
        if (ciclo != 0u && ciclo == dados->ultimo_ciclo_concluido) {
            confirmacao = 1u;
        } else if (dados->corte.ativo != 0u &&
                   dados->corte.id_ciclo == ciclo) {
            struct corte_mensal anterior = dados->corte;
            int entrada_compativel = 1;
            for (i = 0u; i < MUNICIPALITIES_PER_STATE; ++i) {
                unsigned int servico;
                for (servico = 0u; servico < SERVICE_COUNT; ++servico) {
                    if (debitos[i][servico] > INT32_MAX) {
                        errno = ERANGE;
                        return -1;
                    }
                }
            }
            if (dados->corte.plano_pronto != 0u) {
                if (memcmp(dados->corte.deficit_estadual, deficit,
                           sizeof(deficit)) != 0)
                    entrada_compativel = 0;
                for (i = 0u; i < MUNICIPALITIES_PER_STATE; ++i)
                    for (uint32_t servico = 0u; servico < SERVICE_COUNT;
                         ++servico)
                        if (dados->corte.debitos_municipais_recebidos[i][servico] !=
                            (int32_t)debitos[i][servico])
                            entrada_compativel = 0;
            } else {
                memcpy(dados->corte.deficit_estadual, deficit, sizeof(deficit));
                for (i = 0u; i < MUNICIPALITIES_PER_STATE; ++i)
                    for (uint32_t servico = 0u; servico < SERVICE_COUNT;
                         ++servico)
                        dados->corte.debitos_municipais_recebidos[i][servico] =
                            (int32_t)debitos[i][servico];
            }
            if (entrada_compativel &&
                persistir_plano_cotas(dados, codigo_estado, cotas) == 0) {
                /* ACK estadual confirma somente o recebimento persistido da
                 * compensação. A distribuição municipal continua em etapa
                 * independente, controlada pelas máscaras locais. */
                confirmacao = 1u;
            } else {
                int erro = entrada_compativel ? errno : EPROTO;
                if (dados->corte.plano_pronto == 0u) {
                    dados->corte = anterior;
                    (void)salvar_dados_estado(dados);
                }
                errno = erro;
            }
        }
        write_u64(resposta, ciclo);
        resposta[8] = confirmacao;
        return send_frame(descritor_federacao, MSG_STATE_ALLOCATION_ACK,
                          resposta, (uint32_t)sizeof(resposta));
    }

    errno = EPROTO;
    return -1;
}

static void encerrar_municipios(
    struct municipio_local municipios[MUNICIPALITIES_PER_STATE])
{
    unsigned int indice;
    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        uint16_t codigo_municipio =
            datasus_municipality_global_id(estado_rpc_id, indice);
        if (municipios[indice].descritor >= 0) {
            /* O RPC encerra normalmente; o quadro TCP é apenas fallback
             * para processos municipais ainda executando uma versão antiga. */
            if (rpc_municipality_shutdown(codigo_municipio, "127.0.0.1") != 1)
                (void)send_frame(municipios[indice].descritor,
                                  MSG_STATE_SHUTDOWN, NULL, 0u);
            close(municipios[indice].descritor);
            municipios[indice].descritor = -1;
        }
    }
    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        if (municipios[indice].pid > 0)
            (void)waitpid(municipios[indice].pid, NULL, 0);
    }
}

int main(int quantidade_argumentos, char **argumentos)
{
    const char *endereco_bind = "0.0.0.0";
    const char *endereco_anunciado = "127.0.0.1";
    const char *endpoint_federacao = NULL;
    const char *diretorio_dados = "data";
    const char *diretorio_csv = "usuarios";
    unsigned long codigo_estado_lido = MAX_STATES;
    unsigned long porta_estado_lida = 0ul;
    char endereco_federacao[TAMANHO_ENDERECO];
    uint16_t porta_federacao = 0u;
    int porta_explicita = 0;
    int registro_confirmado = 0;
    int servidor;
    int descritor_federacao = -1;
    struct municipio_local municipios[MUNICIPALITIES_PER_STATE];
    struct dados_estado dados;
    struct sigaction acao;
    time_t proxima_tentativa = 0;
    unsigned int indice;

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        municipios[indice].descritor = -1;
        municipios[indice].pid = -1;
    }
    memset(&dados, 0, sizeof(dados));
    for (indice = 1; indice < (unsigned int)quantidade_argumentos; ++indice) {
        if (strcmp(argumentos[indice], "--help") == 0) {
            uso(argumentos[0]);
            return 0;
        } else if (strcmp(argumentos[indice], "--id") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], MAX_STATES - 1u,
                               &codigo_estado_lido) < 0) {
                uso(argumentos[0]);
                return 2;
            }
        } else if (strcmp(argumentos[indice], "--port") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], 65535ul, &porta_estado_lida) < 0 ||
                porta_estado_lida == 0ul) {
                uso(argumentos[0]);
                return 2;
            }
            porta_explicita = 1;
        } else if (strcmp(argumentos[indice], "--federacao") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endpoint_federacao = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--bind") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endereco_bind = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--anunciar") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endereco_anunciado = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--data-dir") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            diretorio_dados = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--csv-dir") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            diretorio_csv = argumentos[++indice];
        } else {
            uso(argumentos[0]);
            return 2;
        }
    }
    if (!datasus_municipality_configuration_valid() ||
        codigo_estado_lido >= MAX_STATES || endpoint_federacao == NULL) {
        uso(argumentos[0]);
        return 2;
    }
    if (parse_endpoint(endpoint_federacao, endereco_federacao,
                         sizeof(endereco_federacao), &porta_federacao) < 0) {
        uso(argumentos[0]);
        return 2;
    }
    if (!porta_explicita)
        porta_estado_lida = PORTA_ESTADO_BASE + codigo_estado_lido;

    memset(&acao, 0, sizeof(acao));
    acao.sa_handler = sinalizar_encerramento;
    sigemptyset(&acao.sa_mask);
    (void)sigaction(SIGINT, &acao, NULL);
    (void)sigaction(SIGTERM, &acao, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    if (carregar_dados_estado(&dados, diretorio_dados,
                              (uint8_t)codigo_estado_lido) < 0 ||
        carregar_transacoes_estado(&dados) < 0 ||
        reconciliar_sequencias_transacoes(&dados,
            (uint8_t)codigo_estado_lido) < 0) {
        perror("Não foi possível carregar os dados persistentes do Estado");
        free(dados.transacoes);
        free(dados.fila_rpc_pendente);
        free(dados.indice_hash_transacoes);
        return 1;
    }
    estado_rpc_dados = &dados;
    estado_rpc_id = (uint8_t)codigo_estado_lido;
    servidor = tcp_listen(endereco_bind, (uint16_t)porta_estado_lida,
                          MUNICIPALITIES_PER_STATE);
    if (servidor < 0) {
        perror("Não foi possível abrir a porta do Estado");
        return 1;
    }
    /* Os Municípios são criados por fork antes de iniciar a thread RPC do
     * Estado. Assim, o filho nunca herda um processo multithreaded. */
    if (iniciar_municipios(municipios, (uint8_t)codigo_estado_lido, servidor,
                           diretorio_dados, diretorio_csv) < 0) {
        perror("Não foi possível iniciar os Municípios");
        encerrar_municipios(municipios);
        close(servidor);
        return 1;
    }
    if (rpc_service_start(estado_rpc_id) < 0) {
        perror("Não foi possível iniciar o serviço ONC RPC do Estado (verifique rpcbind)");
        encerrar_municipios(municipios);
        close(servidor);
        return 1;
    }

    if (registrar_na_federacao(endereco_federacao,
                               porta_federacao,
                               endereco_anunciado,
                               (uint8_t)codigo_estado_lido,
                               (uint16_t)porta_estado_lida) == 0) {
        registro_confirmado = 1;
    } else {
        fprintf(stderr, "Federação ainda não disponível; o Estado tentará "
                "registrar-se novamente.\n");
        proxima_tentativa = time(NULL) + 10;
    }

    printf("Estado %lu ouvindo em %s:%lu com %u Municípios.\n",
           codigo_estado_lido, endereco_bind, porta_estado_lida,
           MUNICIPALITIES_PER_STATE);
    fflush(stdout);
    while (continuar_executando) {
        struct pollfd descritores[2u + MUNICIPALITIES_PER_STATE];
        struct evento_descritor eventos[2u + MUNICIPALITIES_PER_STATE];
        nfds_t quantidade = 0;
        int resultado;
        int espera = 1000;

        descritores[quantidade].fd = servidor;
        descritores[quantidade].events = POLLIN;
        descritores[quantidade].revents = 0;
        eventos[quantidade].type = EVENTO_SERVIDOR;
        eventos[quantidade++].indice = 0u;

        if (descritor_federacao >= 0) {
            descritores[quantidade].fd = descritor_federacao;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            eventos[quantidade].type = EVENTO_FEDERACAO;
            eventos[quantidade++].indice = 0u;
        }
        for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
            if (municipios[indice].descritor < 0)
                continue;
            descritores[quantidade].fd = municipios[indice].descritor;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            eventos[quantidade].type = EVENTO_MUNICIPIO;
            eventos[quantidade++].indice = indice;
        }
        if (!registro_confirmado && time(NULL) >= proxima_tentativa)
            espera = 0;
        resultado = poll(descritores, quantidade, espera);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (!registro_confirmado && time(NULL) >= proxima_tentativa) {
            if (registrar_na_federacao(endereco_federacao,
                                       porta_federacao,
                                       endereco_anunciado,
                                       (uint8_t)codigo_estado_lido,
                                       (uint16_t)porta_estado_lida) == 0) {
                registro_confirmado = 1;
                fprintf(stderr, "Estado %lu registrado na Federação.\n",
                        codigo_estado_lido);
            } else {
                proxima_tentativa = time(NULL) + 10;
            }
        }
        if (dados.corte.ativo != 0u && dados.corte.plano_pronto != 0u) {
            uint32_t totais[SERVICE_COUNT];
            memcpy(totais, dados.corte.totais, sizeof(totais));
            if (distribuir_cotas(&dados, (uint8_t)codigo_estado_lido,
                                 totais) < 0 && errno != EAGAIN) {
                fprintf(stderr,
                        "Estado %lu mantém a distribuição municipal do ciclo "
                        "pendente: %s.\n",
                        codigo_estado_lido, strerror(errno));
            }
        }
        if (resultado <= 0) {
            (void)processar_fila_rpc_pendente(&dados,
                                              (uint8_t)codigo_estado_lido);
            continue;
        }
        {
            nfds_t posicao;
            for (posicao = 0; posicao < quantidade; ++posicao) {
                if (descritores[posicao].revents == 0)
                    continue;
                if (eventos[posicao].type == EVENTO_SERVIDOR &&
                    (descritores[posicao].revents & POLLIN) != 0) {
                    int novo_descritor =
                        aceitar_federacao(servidor,
                                          (uint8_t)codigo_estado_lido);
                    if (novo_descritor >= 0) {
                        if (descritor_federacao >= 0)
                            close(descritor_federacao);
                        descritor_federacao = novo_descritor;
                        registro_confirmado = 1;
                        fprintf(stderr,
                                "Federação conectada ao Estado %lu.\n",
                                codigo_estado_lido);
                        break;
                    }
                } else if (eventos[posicao].type == EVENTO_FEDERACAO) {
                    if ((descritores[posicao].revents &
                         (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                        close(descritor_federacao);
                        descritor_federacao = -1;
                        registro_confirmado = 0;
                        proxima_tentativa = time(NULL) + 10;
                    } else if ((descritores[posicao].revents & POLLIN) != 0) {
                        struct frame requisicao;
                        int recebido =
                            recv_frame(descritor_federacao, &requisicao);
                        int resultado_federacao = -1;
                        if (recebido == 1) {
                            (void)pthread_mutex_lock(&estado_dados_mutex);
                            resultado_federacao = atender_federacao(
                                &dados, (uint8_t)codigo_estado_lido,
                                descritor_federacao, &requisicao);
                            (void)pthread_mutex_unlock(&estado_dados_mutex);
                        }
                        if (recebido != 1 || resultado_federacao < 0) {
                            if (recebido == 1)
                                free_frame(&requisicao);
                            close(descritor_federacao);
                            descritor_federacao = -1;
                            registro_confirmado = 0;
                            proxima_tentativa = time(NULL) + 10;
                        } else {
                            free_frame(&requisicao);
                        }
                    }
                } else if (eventos[posicao].type == EVENTO_MUNICIPIO) {
                    unsigned int indice_municipio = eventos[posicao].indice;
                    if ((descritores[posicao].revents &
                         (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                        close(municipios[indice_municipio].descritor);
                        municipios[indice_municipio].descritor = -1;
                    } else if ((descritores[posicao].revents & POLLIN) != 0) {
                        struct frame requisicao;
                        int recebido = recv_frame(
                            municipios[indice_municipio].descritor, &requisicao);
                        uint16_t codigo_municipio =
                            datasus_municipality_global_id(
                                (unsigned int)codigo_estado_lido,
                                indice_municipio);
                        if (recebido != 1 ||
                            atender_municipio(&dados,
                                              (uint8_t)codigo_estado_lido,
                                              codigo_municipio,
                                              municipios[indice_municipio]
                                                  .descritor,
                                              &requisicao) < 0) {
                            if (recebido == 1)
                                free_frame(&requisicao);
                            close(municipios[indice_municipio].descritor);
                            municipios[indice_municipio].descritor = -1;
                        } else {
                            free_frame(&requisicao);
                        }
                    }
                }
            }
        }
        (void)processar_fila_rpc_pendente(&dados,
                                          (uint8_t)codigo_estado_lido);
    }

    if (descritor_federacao >= 0)
        close(descritor_federacao);
    encerrar_municipios(municipios);
    close(servidor);
    rpc_service_stop((uint8_t)codigo_estado_lido);
    free(dados.transacoes);
    free(dados.fila_rpc_pendente);
    free(dados.indice_hash_transacoes);
    return 0;
}
