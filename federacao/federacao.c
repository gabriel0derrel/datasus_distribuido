#include "model.h"
#include "network.h"
#include "persistence.h"
#include "protocol.h"

#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define PORTA_FEDERACAO_PADRAO 1701u
#define INTERVALO_MENSAL_SEGUNDOS 300u
#define TEMPO_RETORNO_ESTADO_SEGUNDOS 240u
#define TEMPO_IDENTIFICACAO_ESTADO_SEGUNDOS 5u
#define TAMANHO_ENDERECO 256u
#define MARCA_FEDERACAO UINT32_C(0x46454432)
#define MARCA_PILHA_ESTADUAL UINT32_C(0x50444531)
#define MARCA_PILHA_MUNICIPAL UINT32_C(0x50444d31)

struct estado_persistente {
    char endereco[TAMANHO_ENDERECO];
    uint16_t porta;
    uint8_t cadastrado;
    uint8_t relatorio_recebido;
    uint8_t compensacao_calculada;
    uint8_t confirmacao_recebida;
    uint8_t compensacao_enviada;
    uint8_t inativo;
    uint64_t id_ciclo;
};

struct relatorio_persistente {
    uint64_t obrigacoes[SERVICE_COUNT];
};

struct dados_federacao {
    uint32_t marca;
    uint32_t versao;
    uint64_t id_ciclo;
    uint32_t participantes;
    uint8_t ciclo_ativo;
    int32_t dividas_estaduais[DEBT_TABLE_SIZE];
    struct estado_persistente estados[MAX_STATES];
    struct relatorio_persistente relatorios[MAX_STATES];
    uint64_t inicio_ciclo;
    uint64_t proximo_ciclo;
};

struct estado_conectado {
    int descritor;
    uint8_t relatorio_solicitado;
    uint8_t compensacao_enviada;
};

struct divida_estadual {
    uint64_t id_ciclo;
    uint8_t estado_credor;
    uint8_t estado_devedor;
    uint8_t servico;
    uint8_t credito_compensado;
    uint8_t debito_compensado;
    uint64_t quantidade;
    uint64_t ciclo_credito;
    uint64_t ciclo_debito;
};

struct divida_municipal_recebida {
    uint64_t id_ciclo;
    uint8_t estado_credor;
    uint8_t estado_devedor;
    uint16_t municipio_global;
    uint8_t credito_compensado;
    uint8_t debito_compensado;
    uint64_t quantidade[SERVICE_COUNT];
    uint64_t ciclo_credito;
    uint64_t ciclo_debito;
};

struct divida_municipal_relatorio {
    uint8_t estado_devedor;
    uint16_t municipio_global;
    uint64_t quantidade[SERVICE_COUNT];
};

struct divida_agrupada {
    uint16_t municipio_global;
    uint64_t quantidade[SERVICE_COUNT];
};

static volatile sig_atomic_t continuar_executando = 1;

static void sinalizar_encerramento(int sinal)
{
    (void)sinal;
    continuar_executando = 0;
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
            "Uso: %s [--bind ENDERECO] [--port PORTA] [--data-dir DIRETORIO]\n",
            programa);
}

static int salvar_dados(const char *caminho,
                        const struct dados_federacao *dados)
{
    return save_file_atomic(caminho, dados, sizeof(*dados));
}

static int carregar_dados(const char *caminho,
                          struct dados_federacao *dados)
{
    int resultado = load_file_exact(caminho, dados, sizeof(*dados));

    if (resultado < 0)
        return -1;
    if (resultado == 0) {
        memset(dados, 0, sizeof(*dados));
        dados->marca = MARCA_FEDERACAO;
        dados->versao = 5u;
        dados->proximo_ciclo = (uint64_t)time(NULL) + INTERVALO_MENSAL_SEGUNDOS;
        return salvar_dados(caminho, dados);
    }
    if (dados->marca != MARCA_FEDERACAO || dados->versao != 5u ||
        dados->ciclo_ativo > 1u) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int caminho_pilha(const char *diretorio, char *destino,
                         size_t tamanho, const char *nome)
{
    if (snprintf(destino, tamanho, "%s/%s", diretorio, nome) >=
        (int)tamanho) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int caminho_compensacao(const char *diretorio, char *destino,
                               size_t tamanho, unsigned int estado)
{
    if (snprintf(destino, tamanho, "%s/compensacao_estado_%u.bin",
                 diretorio, estado) >= (int)tamanho) {
        errno = ENAMETOOLONG;
        return -1;
    }
    return 0;
}

static int configurar_timeout_segundos(int descritor, time_t segundos)
{
    struct timeval limite;
    limite.tv_sec = segundos;
    limite.tv_usec = 0;
    if (setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                   sizeof(limite)) < 0 ||
        setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                   sizeof(limite)) < 0)
        return -1;
    return 0;
}

static void desconectar_estado(struct estado_conectado conexoes[MAX_STATES],
                              unsigned int codigo_estado)
{
    if (conexoes[codigo_estado].descritor >= 0)
        close(conexoes[codigo_estado].descritor);
    memset(&conexoes[codigo_estado], 0, sizeof(conexoes[codigo_estado]));
    conexoes[codigo_estado].descritor = -1;
}

static int adicionar_divida_estadual(struct divida_estadual **pilha,
                                     size_t *quantidade,
                                     const struct divida_estadual *registro)
{
    struct divida_estadual *nova_pilha;
    if (*quantidade == SIZE_MAX / sizeof(*nova_pilha)) {
        errno = EOVERFLOW;
        return -1;
    }
    nova_pilha = realloc(*pilha, (*quantidade + 1u) * sizeof(*nova_pilha));
    if (nova_pilha == NULL)
        return -1;
    *pilha = nova_pilha;
    (*pilha)[(*quantidade)++] = *registro;
    return 0;
}

static int adicionar_divida_municipal(
    struct divida_municipal_recebida **pilha, size_t *quantidade,
    const struct divida_municipal_recebida *registro)
{
    struct divida_municipal_recebida *nova_pilha;
    if (*quantidade == SIZE_MAX / sizeof(*nova_pilha)) {
        errno = EOVERFLOW;
        return -1;
    }
    nova_pilha = realloc(*pilha, (*quantidade + 1u) * sizeof(*nova_pilha));
    if (nova_pilha == NULL)
        return -1;
    *pilha = nova_pilha;
    (*pilha)[(*quantidade)++] = *registro;
    return 0;
}

static int salvar_pilhas(
    const char *diretorio,
    const struct divida_estadual *pilha_estadual,
    size_t quantidade_estadual,
    const struct divida_municipal_recebida *pilha_municipal,
    size_t quantidade_municipal)
{
    char caminho[PATH_MAX];

    if (caminho_pilha(diretorio, caminho, sizeof(caminho),
                      "pilha_dividas_estaduais.bin") < 0 ||
        save_records_atomic(caminho, MARCA_PILHA_ESTADUAL,
                            pilha_estadual, quantidade_estadual,
                            sizeof(*pilha_estadual)) < 0)
        return -1;
    if (caminho_pilha(diretorio, caminho, sizeof(caminho),
                      "pilha_dividas_municipais.bin") < 0 ||
        save_records_atomic(caminho, MARCA_PILHA_MUNICIPAL,
                            pilha_municipal, quantidade_municipal,
                            sizeof(*pilha_municipal)) < 0)
        return -1;
    return 0;
}

static int carregar_pilhas(const char *diretorio,
                          struct divida_estadual **pilha_estadual,
                          size_t *quantidade_estadual,
                          struct divida_municipal_recebida **pilha_municipal,
                          size_t *quantidade_municipal)
{
    char caminho[PATH_MAX];

    if (caminho_pilha(diretorio, caminho, sizeof(caminho),
                      "pilha_dividas_estaduais.bin") < 0 ||
        load_records(caminho, MARCA_PILHA_ESTADUAL,
                     (void **)pilha_estadual, quantidade_estadual,
                     sizeof(**pilha_estadual)) < 0)
        return -1;
    if (caminho_pilha(diretorio, caminho, sizeof(caminho),
                      "pilha_dividas_municipais.bin") < 0 ||
        load_records(caminho, MARCA_PILHA_MUNICIPAL,
                     (void **)pilha_municipal, quantidade_municipal,
                     sizeof(**pilha_municipal)) < 0)
        return -1;
    return 0;
}

static int reiniciar_ciclo(const char *caminho_dados,
                           struct dados_federacao *dados)
{
    unsigned int estado;
    uint32_t participantes = 0u;
    time_t agora;

    for (estado = 0; estado < MAX_STATES; ++estado)
        if (dados->estados[estado].cadastrado)
            participantes |= UINT32_C(1) << estado;
    if (participantes == 0u) {
        fprintf(stderr, "Nenhum Estado cadastrado; ciclo mensal adiado.\n");
        dados->proximo_ciclo = (uint64_t)time(NULL) + INTERVALO_MENSAL_SEGUNDOS;
        return salvar_dados(caminho_dados, dados);
    }
    if (dados->id_ciclo == UINT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    agora = time(NULL);
    if (agora < 0)
        return -1;
    ++dados->id_ciclo;
    dados->participantes = participantes;
    dados->ciclo_ativo = 1u;
    dados->inicio_ciclo = (uint64_t)agora;
    do {
        dados->proximo_ciclo += INTERVALO_MENSAL_SEGUNDOS;
    } while (dados->proximo_ciclo <= (uint64_t)agora);
    memset(dados->dividas_estaduais, 0, sizeof(dados->dividas_estaduais));
    for (estado = 0; estado < MAX_STATES; ++estado) {
        struct estado_persistente *cadastro = &dados->estados[estado];
        if (!cadastro->cadastrado)
            continue;
        cadastro->inativo = 0u;
        if (cadastro->id_ciclo != 0u && !cadastro->confirmacao_recebida)
            continue;
        cadastro->id_ciclo = dados->id_ciclo;
        memset(&dados->relatorios[estado], 0, sizeof(dados->relatorios[estado]));
        cadastro->relatorio_recebido = 0u;
        cadastro->compensacao_calculada = 0u;
        cadastro->confirmacao_recebida = 0u;
        cadastro->compensacao_enviada = 0u;
        cadastro->inativo = 0u;
    }
    return salvar_dados(caminho_dados, dados);
}

static int solicitar_relatorio(struct estado_conectado conexoes[MAX_STATES],
                               unsigned int estado, uint64_t id_ciclo)
{
    uint8_t corpo[8];
    write_u64(corpo, id_ciclo);
    return send_frame(conexoes[estado].descritor, MSG_FED_TABLE_REQUEST,
                      corpo, sizeof(corpo));
}

static int validar_relatorio(uint8_t remetente,
                             const int32_t dividas[DEBT_TABLE_SIZE],
                             const struct divida_municipal_relatorio *registros,
                             size_t quantidade)
{
    uint64_t totais[DEBT_TABLE_SIZE] = {0};
    size_t indice;
    unsigned int estado;
    unsigned int servico;

    for (indice = 0; indice < quantidade; ++indice) {
        const struct divida_municipal_relatorio *registro = &registros[indice];
        if (registro->estado_devedor == remetente ||
            registro->estado_devedor >= MAX_STATES ||
            registro->municipio_global >= MAX_MUNICIPALITIES ||
            registro->municipio_global / MUNICIPALITIES_PER_STATE !=
                registro->estado_devedor) {
            errno = EINVAL;
            return -1;
        }
        for (size_t anterior = 0; anterior < indice; ++anterior) {
            if (registros[anterior].municipio_global == registro->municipio_global) {
                errno = EINVAL;
                return -1;
            }
        }
        for (servico = 0; servico < SERVICE_COUNT; ++servico) {
            unsigned int posicao = debt_index(
                registro->estado_devedor, (enum servico)servico);
            if (totais[posicao] >
                UINT64_MAX - registro->quantidade[servico]) {
                errno = ERANGE;
                return -1;
            }
            totais[posicao] += registro->quantidade[servico];
        }
    }
    for (estado = 0; estado < MAX_STATES; ++estado) {
        for (servico = 0; servico < SERVICE_COUNT; ++servico) {
            unsigned int posicao =
                debt_index((uint8_t)estado, (enum servico)servico);
            int32_t esperado = dividas[posicao];
            if (esperado < 0 ||
                (estado == remetente && esperado != 0) ||
                (estado != remetente &&
                 totais[posicao] != (uint64_t)esperado)) {
                errno = EINVAL;
                return -1;
            }
        }
    }
    return 0;
}

static int receber_relatorio(
    const struct frame *resposta, const char *diretorio, const char *caminho_dados,
    struct dados_federacao *dados, unsigned int estado,
    struct divida_estadual **pilha_estadual, size_t *quantidade_estadual,
    struct divida_municipal_recebida **pilha_municipal,
    size_t *quantidade_municipal)
{
    struct relatorio_persistente relatorio = {{0}};
    struct divida_municipal_relatorio *registros = NULL;
    int32_t dividas[DEBT_TABLE_SIZE] = {0};
    size_t quantidade_estadual_anterior = *quantidade_estadual;
    size_t quantidade_municipal_anterior = *quantidade_municipal;
    uint64_t id_ciclo;
    uint32_t quantidade;
    size_t cabecalho = 9u + DEBT_TABLE_SIZE * 4u +
                       SERVICE_COUNT * 8u + 4u;
    size_t tamanho_esperado;
    size_t indice;
    if (resposta->type != MSG_STATE_DEBT_TABLE ||
        resposta->length < cabecalho) {
        errno = EPROTO;
        return -1;
    }
    id_ciclo = read_u64(resposta->body);
    if (id_ciclo != dados->estados[estado].id_ciclo || resposta->body[8] != estado) {
        errno = EPROTO;
        return -1;
    }
    for (indice = 0; indice < DEBT_TABLE_SIZE; ++indice) {
        uint32_t valor = read_u32(resposta->body + 9u + indice * 4u);
        if (valor > INT32_MAX) {
            errno = ERANGE;
            return -1;
        }
        dividas[indice] = (int32_t)valor;
    }
    for (indice = 0; indice < SERVICE_COUNT; ++indice)
        relatorio.obrigacoes[indice] =
            read_u64(resposta->body + 9u + DEBT_TABLE_SIZE * 4u + indice * 8u);
    quantidade = read_u32(resposta->body + 9u + DEBT_TABLE_SIZE * 4u +
                          SERVICE_COUNT * 8u);
    if (quantidade > (MAX_FRAME_BODY_SIZE - cabecalho) / 19u) {
        errno = EMSGSIZE;
        return -1;
    }
    tamanho_esperado = cabecalho + (size_t)quantidade * 19u;
    if (resposta->length != tamanho_esperado) {
        errno = EPROTO;
        return -1;
    }
    if (quantidade > 0u) {
        registros = calloc(quantidade, sizeof(*registros));
        if (registros == NULL) {
            return -1;
        }
    }
    for (indice = 0; indice < quantidade; ++indice) {
        size_t posicao = cabecalho + indice * 19u;
        registros[indice].estado_devedor = resposta->body[posicao];
        registros[indice].municipio_global =
            read_u16(resposta->body + posicao + 1u);
        registros[indice].quantidade[CONSULTA] =
            read_u64(resposta->body + posicao + 3u);
        registros[indice].quantidade[VACINA] =
            read_u64(resposta->body + posicao + 11u);
    }
    if (validar_relatorio((uint8_t)estado, dividas, registros,
                          quantidade) < 0) {
        free(registros);
        return -1;
    }
    if (dados->estados[estado].relatorio_recebido) {
        free(registros);
        return 0;
    }

    for (indice = 0; indice < DEBT_TABLE_SIZE; ++indice) {
        unsigned int devedor = (unsigned int)(indice / SERVICE_COUNT);
        unsigned int servico = (unsigned int)(indice % SERVICE_COUNT);
        struct divida_estadual divida;
        size_t existente;

        if (devedor == estado || dividas[indice] == 0)
            continue;
        for (existente = 0; existente < *quantidade_estadual; ++existente)
            if ((*pilha_estadual)[existente].id_ciclo == dados->estados[estado].id_ciclo &&
                (*pilha_estadual)[existente].estado_credor == estado &&
                (*pilha_estadual)[existente].estado_devedor == devedor &&
                (*pilha_estadual)[existente].servico == servico)
                break;
        if (existente < *quantidade_estadual)
            continue;
        memset(&divida, 0, sizeof(divida));
        divida.id_ciclo = dados->estados[estado].id_ciclo;
        divida.estado_credor = (uint8_t)estado;
        divida.estado_devedor = (uint8_t)devedor;
        divida.servico = (uint8_t)servico;
        divida.quantidade = (uint64_t)dividas[indice];
        if (adicionar_divida_estadual(pilha_estadual, quantidade_estadual,
                                      &divida) < 0) {
            *quantidade_estadual = quantidade_estadual_anterior;
            free(registros);
            return -1;
        }
    }
    for (indice = 0; indice < quantidade; ++indice) {
        struct divida_municipal_recebida divida;
        size_t existente;

        for (existente = 0; existente < *quantidade_municipal; ++existente)
            if ((*pilha_municipal)[existente].id_ciclo == dados->estados[estado].id_ciclo &&
                (*pilha_municipal)[existente].estado_credor == estado &&
                (*pilha_municipal)[existente].estado_devedor ==
                    registros[indice].estado_devedor &&
                (*pilha_municipal)[existente].municipio_global ==
                    registros[indice].municipio_global)
                break;
        if (existente < *quantidade_municipal)
            continue;
        memset(&divida, 0, sizeof(divida));
        divida.id_ciclo = dados->estados[estado].id_ciclo;
        divida.estado_credor = (uint8_t)estado;
        divida.estado_devedor = registros[indice].estado_devedor;
        divida.municipio_global = registros[indice].municipio_global;
        memcpy(divida.quantidade, registros[indice].quantidade,
               sizeof(divida.quantidade));
        if (adicionar_divida_municipal(pilha_municipal, quantidade_municipal,
                                       &divida) < 0) {
            *quantidade_estadual = quantidade_estadual_anterior;
            *quantidade_municipal = quantidade_municipal_anterior;
            free(registros);
            return -1;
        }
    }
    free(registros);
    if (salvar_pilhas(diretorio, *pilha_estadual, *quantidade_estadual,
                      *pilha_municipal, *quantidade_municipal) < 0)
        return -1;
    dados->relatorios[estado] = relatorio;
    dados->estados[estado].relatorio_recebido = 1u;
    return salvar_dados(caminho_dados, dados);
}

static int relatorios_completos(const struct dados_federacao *dados)
{
    unsigned int estado;
    for (estado = 0; estado < MAX_STATES; ++estado)
        if ((dados->participantes & (UINT32_C(1) << estado)) != 0u &&
            !dados->estados[estado].inativo &&
            !dados->estados[estado].relatorio_recebido)
            return 0;
    return 1;
}

static int somar_quantidade(int64_t *soma, uint64_t valor)
{
    if (valor > INT64_MAX || *soma > INT64_MAX - (int64_t)valor) {
        errno = ERANGE;
        return -1;
    }
    *soma += (int64_t)valor;
    return 0;
}

static int agrupar_dividas_municipais(
    const struct dados_federacao *dados,
    const struct divida_municipal_recebida *pilha,
    size_t quantidade_pilha, unsigned int estado_devedor,
    struct divida_agrupada **agrupadas, size_t *quantidade_agrupadas)
{
    size_t indice;
    *agrupadas = NULL;
    *quantidade_agrupadas = 0u;
    for (indice = 0; indice < quantidade_pilha; ++indice) {
        const struct divida_municipal_recebida *registro = &pilha[indice];
        size_t local;
        struct divida_agrupada *nova;
        if (registro->estado_devedor != estado_devedor ||
            registro->debito_compensado ||
            (!dados->estados[registro->estado_credor].relatorio_recebido &&
             !registro->credito_compensado))
            continue;
        for (local = 0; local < *quantidade_agrupadas; ++local)
            if ((*agrupadas)[local].municipio_global ==
                registro->municipio_global)
                break;
        if (local == *quantidade_agrupadas) {
            if (*quantidade_agrupadas == SIZE_MAX / sizeof(*nova)) {
                errno = EOVERFLOW;
                return -1;
            }
            nova = realloc(*agrupadas,
                           (*quantidade_agrupadas + 1u) * sizeof(*nova));
            if (nova == NULL)
                return -1;
            *agrupadas = nova;
            memset(&(*agrupadas)[local], 0, sizeof(**agrupadas));
            (*agrupadas)[local].municipio_global =
                registro->municipio_global;
            ++*quantidade_agrupadas;
        }
        for (unsigned int servico = 0; servico < SERVICE_COUNT; ++servico) {
            if ((*agrupadas)[local].quantidade[servico] >
                UINT64_MAX - registro->quantidade[servico]) {
                errno = ERANGE;
                return -1;
            }
            (*agrupadas)[local].quantidade[servico] +=
                registro->quantidade[servico];
        }
    }
    return 0;
}

static int criar_compensacao(
    const char *diretorio, const char *caminho_dados,
    struct dados_federacao *dados,
    struct divida_estadual *pilha_estadual,
    size_t quantidade_estadual,
    struct divida_municipal_recebida *pilha_municipal,
    size_t quantidade_municipal, unsigned int estado)
{
    char caminho[PATH_MAX];
    struct divida_agrupada *agrupadas = NULL;
    size_t quantidade_agrupadas = 0;
    size_t tamanho;
    uint8_t *corpo;
    int64_t creditos[SERVICE_COUNT] = {0};
    int64_t debitos[SERVICE_COUNT] = {0};
    unsigned int servico;
    size_t indice;

    for (indice = 0; indice < quantidade_estadual; ++indice) {
        const struct divida_estadual *divida = &pilha_estadual[indice];
        if (divida->estado_credor == estado &&
            !divida->credito_compensado &&
            somar_quantidade(&creditos[divida->servico],
                             divida->quantidade) < 0)
            return -1;
        if (divida->estado_devedor == estado &&
            !divida->debito_compensado &&
            (dados->estados[divida->estado_credor].relatorio_recebido ||
             divida->credito_compensado) &&
            somar_quantidade(&debitos[divida->servico],
                             divida->quantidade) < 0)
            return -1;
    }
    for (servico = 0; servico < SERVICE_COUNT; ++servico) {
        int64_t delta;
        uint64_t pendentes = dados->relatorios[estado].obrigacoes[servico];
        if (pendentes > INT64_MAX) {
            errno = ERANGE;
            return -1;
        }
        if (creditos[servico] - debitos[servico] <
            INT64_MIN + (int64_t)pendentes) {
            errno = ERANGE;
            return -1;
        }
        delta = creditos[servico] - debitos[servico] -
                (int64_t)pendentes;
        if (delta < INT32_MIN || delta > INT32_MAX) {
            errno = ERANGE;
            return -1;
        }
        dados->dividas_estaduais[debt_index((uint8_t)estado,
                                             (enum servico)servico)] =
            (int32_t)delta;
    }
    if (salvar_dados(caminho_dados, dados) < 0)
        return -1;
    if (agrupar_dividas_municipais(dados, pilha_municipal,
                                    quantidade_municipal, estado,
                                    &agrupadas,
                                    &quantidade_agrupadas) < 0)
        return -1;
    if (quantidade_agrupadas > (MAX_FRAME_BODY_SIZE - 45u) / 18u) {
        free(agrupadas);
        errno = EMSGSIZE;
        return -1;
    }
    tamanho = 45u + quantidade_agrupadas * 18u;
    corpo = malloc(tamanho);
    if (corpo == NULL) {
        free(agrupadas);
        return -1;
    }
    write_u64(corpo, dados->estados[estado].id_ciclo);
    corpo[8] = (uint8_t)estado;
    for (servico = 0; servico < SERVICE_COUNT; ++servico) {
        int64_t delta = dados->dividas_estaduais[
            debt_index((uint8_t)estado, (enum servico)servico)];
        int64_t saldo_final = (int64_t)INITIAL_STATE_QUOTA + delta;
        uint64_t estoque = saldo_final > 0 ? (uint64_t)saldo_final : 0u;
        uint64_t deficit = saldo_final < 0
                               ? (uint64_t)(-(saldo_final + 1)) + 1u : 0u;
        write_u64(corpo + 9u + servico * 8u, estoque);
        write_u64(corpo + 25u + servico * 8u, deficit);
    }
    write_u32(corpo + 41u, (uint32_t)quantidade_agrupadas);
    for (indice = 0; indice < quantidade_agrupadas; ++indice) {
        size_t posicao = 45u + indice * 18u;
        write_u16(corpo + posicao, agrupadas[indice].municipio_global);
        write_u64(corpo + posicao + 2u,
                  agrupadas[indice].quantidade[CONSULTA]);
        write_u64(corpo + posicao + 10u,
                  agrupadas[indice].quantidade[VACINA]);
    }
    free(agrupadas);
    /* Liga cada lado da dívida à compensação que de fato o incluiu. */
    for (indice = 0; indice < quantidade_estadual; ++indice) {
        struct divida_estadual *divida = &pilha_estadual[indice];
        if (divida->estado_credor == estado && !divida->credito_compensado)
            divida->ciclo_credito = dados->estados[estado].id_ciclo;
        if (divida->estado_devedor == estado && !divida->debito_compensado &&
            (dados->estados[divida->estado_credor].relatorio_recebido ||
             divida->credito_compensado))
            divida->ciclo_debito = dados->estados[estado].id_ciclo;
    }
    for (indice = 0; indice < quantidade_municipal; ++indice) {
        struct divida_municipal_recebida *divida = &pilha_municipal[indice];
        if (divida->estado_credor == estado && !divida->credito_compensado)
            divida->ciclo_credito = dados->estados[estado].id_ciclo;
        if (divida->estado_devedor == estado && !divida->debito_compensado &&
            (dados->estados[divida->estado_credor].relatorio_recebido ||
             divida->credito_compensado))
            divida->ciclo_debito = dados->estados[estado].id_ciclo;
    }
    if (salvar_pilhas(diretorio, pilha_estadual, quantidade_estadual,
                      pilha_municipal, quantidade_municipal) < 0) {
        free(corpo);
        return -1;
    }
    if (caminho_compensacao(diretorio, caminho, sizeof(caminho),
                            estado) < 0 ||
        save_file_atomic(caminho, corpo, tamanho) < 0) {
        free(corpo);
        return -1;
    }
    free(corpo);
    dados->estados[estado].compensacao_calculada = 1u;
    return salvar_dados(caminho_dados, dados);
}

static int carregar_blob(const char *caminho, uint8_t **dados,
                         uint32_t *tamanho)
{
    unsigned char *imagem = NULL;
    size_t tamanho_imagem;

    if (load_file(caminho, &imagem, &tamanho_imagem) != 1)
        return -1;
    if (tamanho_imagem > MAX_FRAME_BODY_SIZE) {
        free(imagem);
        errno = EMSGSIZE;
        return -1;
    }
    *dados = imagem;
    *tamanho = (uint32_t)tamanho_imagem;
    return 0;
}

static int marcar_compensacao_recebida(
    const char *diretorio, struct dados_federacao *dados,
    struct divida_estadual *pilha_estadual, size_t quantidade_estadual,
    struct divida_municipal_recebida *pilha_municipal,
    size_t quantidade_municipal, unsigned int estado)
{
    size_t indice;
    for (indice = 0; indice < quantidade_estadual; ++indice) {
        struct divida_estadual *divida = &pilha_estadual[indice];
        if (divida->estado_credor == estado &&
            divida->ciclo_credito == dados->estados[estado].id_ciclo)
            divida->credito_compensado = 1u;
        if (divida->estado_devedor == estado &&
            divida->ciclo_debito == dados->estados[estado].id_ciclo)
            divida->debito_compensado = 1u;
    }
    for (indice = 0; indice < quantidade_municipal; ++indice) {
        struct divida_municipal_recebida *divida = &pilha_municipal[indice];
        if (divida->estado_credor == estado &&
            divida->ciclo_credito == dados->estados[estado].id_ciclo)
            divida->credito_compensado = 1u;
        if (divida->estado_devedor == estado &&
            divida->ciclo_debito == dados->estados[estado].id_ciclo)
            divida->debito_compensado = 1u;
    }
    return salvar_pilhas(diretorio, pilha_estadual, quantidade_estadual,
                         pilha_municipal, quantidade_municipal);
}

static int enviar_compensacao(const char *diretorio,
                              const char *caminho_dados,
                              struct dados_federacao *dados,
                              struct estado_conectado conexoes[MAX_STATES],
                              unsigned int estado)
{
    char caminho[PATH_MAX];
    uint8_t *corpo = NULL;
    uint32_t tamanho = 0;
    if (conexoes[estado].descritor < 0) {
        errno = ENOTCONN;
        return -1;
    }
    if (caminho_compensacao(diretorio, caminho, sizeof(caminho), estado) < 0 ||
        carregar_blob(caminho, &corpo, &tamanho) < 0)
        return -1;
    if (send_frame(conexoes[estado].descritor, MSG_FED_ALLOCATION,
                    corpo, tamanho) < 0) {
        free(corpo);
        return -1;
    }
    free(corpo);
    conexoes[estado].compensacao_enviada = 1u;
    dados->estados[estado].compensacao_enviada = 1u;
    return salvar_dados(caminho_dados, dados);
}

static int ciclo_completo(const struct dados_federacao *dados)
{
    unsigned int estado;
    for (estado = 0; estado < MAX_STATES; ++estado)
        if ((dados->participantes & (UINT32_C(1) << estado)) != 0u &&
            !dados->estados[estado].inativo &&
            !dados->estados[estado].confirmacao_recebida)
            return 0;
    return 1;
}

static int finalizar_ciclo(const char *diretorio,
                           const char *caminho_dados,
                           struct dados_federacao *dados,
                           struct divida_estadual **pilha_estadual,
                           size_t *quantidade_estadual,
                           struct divida_municipal_recebida **pilha_municipal,
                           size_t *quantidade_municipal)
{

    memset(dados->dividas_estaduais, 0, sizeof(dados->dividas_estaduais));
    /* Os controles individuais preservam também os ciclos dos inativos. */
    dados->ciclo_ativo = 0u;
    if (salvar_dados(caminho_dados, dados) < 0)
        return -1;

    {
        size_t origem;
        size_t destino = 0u;
        for (origem = 0; origem < *quantidade_estadual; ++origem) {
            struct divida_estadual divida = (*pilha_estadual)[origem];
            if (divida.credito_compensado && divida.debito_compensado)
                continue;
            (*pilha_estadual)[destino++] = divida;
        }
        *quantidade_estadual = destino;
        destino = 0u;
        for (origem = 0; origem < *quantidade_municipal; ++origem) {
            struct divida_municipal_recebida divida =
                (*pilha_municipal)[origem];
            if (divida.credito_compensado && divida.debito_compensado)
                continue;
            (*pilha_municipal)[destino++] = divida;
        }
        *quantidade_municipal = destino;
    }
    if (salvar_pilhas(diretorio, *pilha_estadual, *quantidade_estadual,
                      *pilha_municipal, *quantidade_municipal) < 0)
        return -1;
    return 0;
}

static int receber_registro_estado(
    int servidor, const char *caminho_dados, struct dados_federacao *dados,
    struct estado_conectado conexoes[MAX_STATES], unsigned int *codigo_estado)
{
    struct sockaddr_storage origem;
    socklen_t tamanho_origem = sizeof(origem);
    struct frame requisicao;
    uint8_t confirmacao = 0u;
    int descritor = accept(servidor, (struct sockaddr *)&origem,
                           &tamanho_origem);
    int recebido;

    if (descritor < 0)
        return -1;
    (void)configurar_timeout_segundos(descritor, TEMPO_IDENTIFICACAO_ESTADO_SEGUNDOS);
    recebido = recv_frame(descritor, &requisicao);
    if (recebido != 1) {
        close(descritor);
        return -1;
    }
    if (requisicao.type == MSG_FED_REGISTER &&
        requisicao.length >= 4u) {
        uint8_t id = requisicao.body[0];
        uint16_t porta = read_u16(requisicao.body + 1u);
        uint8_t tamanho_endereco = requisicao.body[3];
        if (id < MAX_STATES && porta != 0u && tamanho_endereco > 0u &&
            requisicao.length == (uint32_t)(4u + tamanho_endereco) &&
            memchr(requisicao.body + 4u, '\0', tamanho_endereco) == NULL) {
            struct estado_persistente *estado = &dados->estados[id];
            if (conexoes[id].descritor >= 0)
                desconectar_estado(conexoes, id);
            memcpy(estado->endereco, requisicao.body + 4u,
                   tamanho_endereco);
            estado->endereco[tamanho_endereco] = '\0';
            estado->porta = porta;
            estado->cadastrado = 1u;
            if (salvar_dados(caminho_dados, dados) == 0) {
                confirmacao = 1u;
                *codigo_estado = id;
            }
        }
    }
    free_frame(&requisicao);
    if (send_frame(descritor, MSG_FED_REGISTER_ACK, &confirmacao, sizeof(confirmacao)) < 0 ||
        confirmacao != 1u) {
        close(descritor);
        return 0;
    }
    conexoes[*codigo_estado].descritor = descritor;
    printf("Estado %u conectado em %s:%u.\n", *codigo_estado,
           dados->estados[*codigo_estado].endereco,
           dados->estados[*codigo_estado].porta);
    return 1;
}

static int executar_ciclo(
    const char *diretorio, const char *caminho_dados,
    struct dados_federacao *dados,
    struct estado_conectado conexoes[MAX_STATES],
    struct divida_estadual **pilha_estadual, size_t *quantidade_estadual,
    struct divida_municipal_recebida **pilha_municipal,
    size_t *quantidade_municipal)
{
    unsigned int estado;
    int prazo_encerrado;

    prazo_encerrado = (uint64_t)time(NULL) >=
        dados->inicio_ciclo + TEMPO_RETORNO_ESTADO_SEGUNDOS;
    for (estado = 0; estado < MAX_STATES; ++estado) {
        struct estado_persistente *controle = &dados->estados[estado];
        struct estado_conectado *conexao = &conexoes[estado];
        if ((dados->participantes & (UINT32_C(1) << estado)) == 0u ||
            controle->confirmacao_recebida)
            continue;
        if (prazo_encerrado && !controle->inativo &&
            (conexao->descritor < 0 || !controle->relatorio_recebido ||
             controle->compensacao_enviada)) {
            controle->inativo = 1u;
            if (salvar_dados(caminho_dados, dados) < 0)
                return -1;
            fprintf(stderr, "Estado %u inativo; etapa do ciclo %" PRIu64
                    " preservada para retomada.\n", estado, dados->id_ciclo);
        }
        if (conexao->descritor < 0 || controle->relatorio_recebido ||
            conexao->relatorio_solicitado)
            continue;
        if (solicitar_relatorio(conexoes, estado, controle->id_ciclo) < 0)
            desconectar_estado(conexoes, estado);
        else
            conexao->relatorio_solicitado = 1u;
    }
    /* Até o prazo, aguardamos todos. Depois, débitos dos ausentes ficam pendentes. */
    if (!relatorios_completos(dados))
        return 0;
    for (estado = 0; estado < MAX_STATES; ++estado) {
        if ((dados->participantes & (UINT32_C(1) << estado)) != 0u &&
            dados->estados[estado].relatorio_recebido &&
            conexoes[estado].descritor >= 0 &&
            !dados->estados[estado].compensacao_calculada &&
            criar_compensacao(diretorio, caminho_dados, dados,
                               *pilha_estadual, *quantidade_estadual,
                               *pilha_municipal, *quantidade_municipal,
                               estado) < 0)
            return -1;
    }
    for (estado = 0; estado < MAX_STATES; ++estado) {
        if ((dados->participantes & (UINT32_C(1) << estado)) == 0u ||
            dados->estados[estado].confirmacao_recebida ||
            !dados->estados[estado].compensacao_calculada ||
            conexoes[estado].descritor < 0 ||
            conexoes[estado].compensacao_enviada)
            continue;
        if (enviar_compensacao(diretorio, caminho_dados, dados, conexoes,
                               estado) < 0)
            desconectar_estado(conexoes, estado);
    }
    if (dados->ciclo_ativo && ciclo_completo(dados)) {
        if (finalizar_ciclo(diretorio, caminho_dados, dados,
                            pilha_estadual, quantidade_estadual,
                            pilha_municipal, quantidade_municipal) < 0)
            return -1;
        printf("Ciclo mensal concluído.\n");
        fflush(stdout);
    }
    return 0;
}

static int receber_mensagem_estado(
    const char *diretorio, const char *caminho_dados,
    struct dados_federacao *dados, unsigned int estado,
    struct estado_conectado conexoes[MAX_STATES],
    struct divida_estadual **pilha_estadual, size_t *quantidade_estadual,
    struct divida_municipal_recebida **pilha_municipal,
    size_t *quantidade_municipal)
{
    struct frame mensagem;
    int resultado = -1;
    time_t espera = TEMPO_IDENTIFICACAO_ESTADO_SEGUNDOS;
    time_t restante = (time_t)(dados->inicio_ciclo + TEMPO_RETORNO_ESTADO_SEGUNDOS) - time(NULL);
    if (dados->ciclo_ativo && restante > 0 && restante < espera)
        espera = restante;
    if (configurar_timeout_segundos(conexoes[estado].descritor, espera) < 0 ||
        recv_frame(conexoes[estado].descritor, &mensagem) != 1)
        return -1;
    if ((dados->participantes & (UINT32_C(1) << estado)) != 0u) {
        if (mensagem.type == MSG_STATE_DEBT_TABLE) {
            resultado = receber_relatorio(&mensagem, diretorio, caminho_dados,
                                           dados, estado, pilha_estadual,
                                           quantidade_estadual, pilha_municipal,
                                           quantidade_municipal);
        } else if (mensagem.type == MSG_STATE_ALLOCATION_ACK &&
                   mensagem.length == 9u &&
                   read_u64(mensagem.body) == dados->estados[estado].id_ciclo &&
                   mensagem.body[8] == 1u &&
                   dados->estados[estado].compensacao_enviada) {
            resultado = marcar_compensacao_recebida(
                diretorio, dados, *pilha_estadual, *quantidade_estadual,
                *pilha_municipal, *quantidade_municipal, estado);
            if (resultado == 0) {
                dados->estados[estado].confirmacao_recebida = 1u;
                resultado = salvar_dados(caminho_dados, dados);
            }
        }
    }
    free_frame(&mensagem);
    return resultado;
}

int main(int quantidade_argumentos, char **argumentos)
{
    const char *endereco_bind = "0.0.0.0";
    const char *diretorio_dados = "data/federacao";
    unsigned long porta = PORTA_FEDERACAO_PADRAO;
    struct dados_federacao dados;
    struct estado_conectado conexoes[MAX_STATES];
    struct divida_estadual *pilha_estadual = NULL;
    struct divida_municipal_recebida *pilha_municipal = NULL;
    size_t quantidade_estadual = 0u;
    size_t quantidade_municipal = 0u;
    char caminho_dados[PATH_MAX];
    unsigned int indice;
    struct sigaction acao;
    int servidor;

    memset(conexoes, 0, sizeof(conexoes));
    for (indice = 0; indice < MAX_STATES; ++indice)
        conexoes[indice].descritor = -1;
    static const struct option opcoes[] = {
        {"bind", required_argument, NULL, 'b'},
        {"port", required_argument, NULL, 'p'},
        {"data-dir", required_argument, NULL, 'd'},
        {"help", no_argument, NULL, 'h'},
        {NULL, 0, NULL, 0}
    };
    int opcao;
    opterr = 0;
    while ((opcao = getopt_long(quantidade_argumentos, argumentos, "+", opcoes, NULL)) != -1) {
        switch (opcao) {
        case 'b': endereco_bind = optarg; break;
        case 'd': diretorio_dados = optarg; break;
        case 'p':
            if (converter_uint(optarg, 65535ul, &porta) < 0 || porta == 0ul)
                goto argumentos_invalidos;
            break;
        case 'h': uso(argumentos[0]); return 0;
        default: goto argumentos_invalidos;
        }
    }
    if (optind != quantidade_argumentos)
        goto argumentos_invalidos;
    if (ensure_directory(diretorio_dados) < 0 ||
        snprintf(caminho_dados, sizeof(caminho_dados),
                 "%s/federacao.bin", diretorio_dados) >=
            (int)sizeof(caminho_dados)) {
        perror("Não foi possível preparar a persistência da Federação");
        return 1;
    }
    if (carregar_dados(caminho_dados, &dados) < 0) {
        perror("Não foi possível carregar os dados da Federação");
        return 1;
    }
    if (carregar_pilhas(diretorio_dados, &pilha_estadual,
                        &quantidade_estadual, &pilha_municipal,
                        &quantidade_municipal) < 0) {
        perror("Não foi possível carregar as pilhas de dívidas");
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
    printf("Federação ouvindo em %s:%lu; ciclo mensal a cada 5 minutos.\n",
           endereco_bind, porta);
    fflush(stdout);
    while (continuar_executando) {
        struct pollfd descritores[MAX_STATES + 1u];
        int mapa[MAX_STATES + 1u];
        nfds_t quantidade = 0;
        int espera;
        int resultado;
        time_t agora = time(NULL);

        descritores[quantidade].fd = servidor;
        descritores[quantidade].events = POLLIN;
        descritores[quantidade].revents = 0;
        mapa[quantidade++] = -1;
        for (indice = 0; indice < MAX_STATES; ++indice) {
            if (conexoes[indice].descritor < 0)
                continue;
            descritores[quantidade].fd = conexoes[indice].descritor;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            mapa[quantidade++] = (int)indice;
        }
        espera = dados.ciclo_ativo ? 1000 :
            (dados.proximo_ciclo <= (uint64_t)agora ? 0 :
             (int)((dados.proximo_ciclo - (uint64_t)agora) * 1000));
        resultado = poll(descritores, quantidade, espera);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (resultado > 0) {
            for (nfds_t posicao = 0; posicao < quantidade; ++posicao) {
                int id_estado = mapa[posicao];
                if (descritores[posicao].revents == 0)
                    continue;
                if (id_estado == -1 &&
                    (descritores[posicao].revents & POLLIN) != 0) {
                    unsigned int cadastrado = MAX_STATES;
                    (void)receber_registro_estado(
                        servidor, caminho_dados, &dados, conexoes,
                        &cadastrado);
                } else if (id_estado >= 0 &&
                           (descritores[posicao].revents &
                            (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                    desconectar_estado(conexoes, (unsigned int)id_estado);
                } else if (id_estado >= 0 &&
                           (descritores[posicao].revents & POLLIN) != 0) {
                    if (receber_mensagem_estado(
                            diretorio_dados, caminho_dados, &dados,
                            (unsigned int)id_estado, conexoes, &pilha_estadual,
                            &quantidade_estadual, &pilha_municipal,
                            &quantidade_municipal) < 0)
                        desconectar_estado(conexoes, (unsigned int)id_estado);
                }
            }
        }
        if (!dados.ciclo_ativo && (uint64_t)time(NULL) >= dados.proximo_ciclo) {
            for (indice = 0; indice < MAX_STATES; ++indice) {
                if (dados.estados[indice].confirmacao_recebida) {
                    conexoes[indice].relatorio_solicitado = 0u;
                    conexoes[indice].compensacao_enviada = 0u;
                }
            }
            if (reiniciar_ciclo(caminho_dados, &dados) < 0) {
                perror("Não foi possível iniciar o ciclo mensal");
                break;
            }
        }
        if (dados.participantes != 0u) {
            if (executar_ciclo(diretorio_dados, caminho_dados, &dados, conexoes,
                               &pilha_estadual, &quantidade_estadual,
                               &pilha_municipal, &quantidade_municipal) < 0) {
                perror("Não foi possível persistir o ciclo mensal");
                continuar_executando = 0;
            }
        }
    }
    for (indice = 0; indice < MAX_STATES; ++indice)
        desconectar_estado(conexoes, indice);
    free(pilha_estadual);
    free(pilha_municipal);
    close(servidor);
    return 0;

argumentos_invalidos:
    uso(argumentos[0]);
    return 2;
}
