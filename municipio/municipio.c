#include "municipio.h"

#include "model.h"
#include "persistence.h"
#include "protocol.h"
#include "rpc.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <unistd.h>

#define MARCA_MUNICIPIO UINT32_C(0x4d554e32)
#define VERSAO_MUNICIPIO 4u

struct transacao_municipal {
    uint32_t id_transacao;
    uint64_t id_usuario;
    uint8_t servico;
    uint8_t situacao;
    uint16_t motivo_rejeicao;
};

struct cabecalho_arquivo {
    uint32_t marca;
    uint32_t versao;
    int64_t estoque_disponivel[SERVICE_COUNT];
    int64_t estoque_reservado[SERVICE_COUNT];
    uint64_t obrigacoes_pendentes[SERVICE_COUNT];
    uint32_t sequencia_transacoes;
    uint64_t ultima_linha_csv;
    uint64_t ultimo_ciclo_aplicado;
    uint64_t quantidade_historico;
    uint64_t quantidade_fila;
};

struct dados_municipio {
    struct cabecalho_arquivo estado;
    struct transacao_municipal *historico;
    size_t quantidade_historico;
    size_t capacidade_historico;
    uint32_t *fila;
    size_t quantidade_fila;
    size_t capacidade_fila;
};

static const char *nome_servico(enum servico servico)
{
    return servico == CONSULTA ? "consulta" : "vacina";
}

static int reservar_historico(struct dados_municipio *dados)
{
    size_t nova_capacidade;
    struct transacao_municipal *novo;

    if (dados->quantidade_historico < dados->capacidade_historico)
        return 0;
    nova_capacidade = dados->capacidade_historico == 0u
                          ? 16u : dados->capacidade_historico * 2u;
    if (nova_capacidade > SIZE_MAX / sizeof(*novo)) {
        errno = EOVERFLOW;
        return -1;
    }
    novo = realloc(dados->historico, nova_capacidade * sizeof(*novo));
    if (novo == NULL)
        return -1;
    dados->historico = novo;
    dados->capacidade_historico = nova_capacidade;
    return 0;
}

static int reservar_fila(struct dados_municipio *dados)
{
    size_t nova_capacidade;
    uint32_t *novo;

    if (dados->quantidade_fila < dados->capacidade_fila)
        return 0;
    nova_capacidade = dados->capacidade_fila == 0u
                          ? 16u : dados->capacidade_fila * 2u;
    if (nova_capacidade > SIZE_MAX / sizeof(*novo)) {
        errno = EOVERFLOW;
        return -1;
    }
    novo = realloc(dados->fila, nova_capacidade * sizeof(*novo));
    if (novo == NULL)
        return -1;
    dados->fila = novo;
    dados->capacidade_fila = nova_capacidade;
    return 0;
}

static int salvar_dados(const char *caminho, struct dados_municipio *dados)
{
    dados->estado.quantidade_historico = dados->quantidade_historico;
    dados->estado.quantidade_fila = dados->quantidade_fila;
    struct colecao_arquivo colecoes[] = {
        {&dados->estado.quantidade_historico, sizeof(*dados->historico), dados->historico},
        {&dados->estado.quantidade_fila, sizeof(*dados->fila), dados->fila}
    };
    return salvar_colecoes(caminho, &dados->estado, sizeof(dados->estado),
                           colecoes, 2u);
}

static int validar_dados_municipais(const struct dados_municipio *dados,
                                    uint16_t municipio_global);

static int carregar_dados(const char *caminho, uint16_t municipio_global,
                          struct dados_municipio *dados)
{
    memset(dados, 0, sizeof(*dados));
    dados->estado.marca = MARCA_MUNICIPIO;
    dados->estado.versao = VERSAO_MUNICIPIO;
    struct colecao_arquivo colecoes[] = {
        {&dados->estado.quantidade_historico, sizeof(*dados->historico), NULL},
        {&dados->estado.quantidade_fila, sizeof(*dados->fila), NULL}
    };
    int resultado = carregar_colecoes(caminho, &dados->estado, sizeof(dados->estado),
                                      colecoes, 2u);
    if (resultado == 0) {
        dados->estado.estoque_disponivel[CONSULTA] = INITIAL_MUNICIPALITY_QUOTA;
        dados->estado.estoque_disponivel[VACINA] = INITIAL_MUNICIPALITY_QUOTA;
        return salvar_dados(caminho, dados);
    }
    if (resultado < 0)
        return -1;
    if (dados->estado.sequencia_transacoes != dados->estado.quantidade_historico) {
        free(colecoes[0].registros);
        free(colecoes[1].registros);
        errno = EINVAL;
        return -1;
    }
    dados->quantidade_historico = (size_t)dados->estado.quantidade_historico;
    dados->quantidade_fila = (size_t)dados->estado.quantidade_fila;
    dados->capacidade_historico = dados->quantidade_historico;
    dados->capacidade_fila = dados->quantidade_fila;
    dados->historico = colecoes[0].registros;
    dados->fila = colecoes[1].registros;
    if (validar_dados_municipais(dados, municipio_global) < 0) {
        int erro = errno;
        free(dados->historico);
        free(dados->fila);
        dados->historico = NULL;
        dados->fila = NULL;
        errno = erro;
        return -1;
    }
    return 0;
}

static void liberar_dados(struct dados_municipio *dados)
{
    free(dados->historico);
    free(dados->fila);
    memset(dados, 0, sizeof(*dados));
}

static char *aparar_espacos(char *texto)
{
    char *fim;

    while (isspace((unsigned char)*texto))
        ++texto;
    fim = texto + strlen(texto);
    while (fim > texto && isspace((unsigned char)fim[-1]))
        --fim;
    *fim = '\0';
    return texto;
}

static int interpretar_servico(char *texto, enum servico *servico)
{
    char *limpo = aparar_espacos(texto);

    if (strcmp(limpo, "0") == 0) {
        *servico = CONSULTA;
        return 0;
    }
    if (strcmp(limpo, "1") == 0) {
        *servico = VACINA;
        return 0;
    }
    return -1;
}

static int validar_id_usuario(uint64_t id_usuario)
{
    uint8_t estado_origem = user_state_id(id_usuario);
    uint16_t municipio_origem = user_municipality_id(id_usuario);

    return municipio_origem < MAX_MUNICIPALITIES &&
           municipio_origem / MUNICIPALITIES_PER_STATE == estado_origem;
}

static int validar_dados_municipais(const struct dados_municipio *dados,
                                    uint16_t municipio_global)
{
    int64_t reservas[SERVICE_COUNT] = {0};
    size_t indice_fila = 0u;

    if (municipio_global >= MAX_MUNICIPALITIES ||
        dados->estado.sequencia_transacoes > TRANSACTION_SEQUENCE_MASK ||
        dados->estado.sequencia_transacoes != dados->quantidade_historico ||
        dados->estado.estoque_disponivel[CONSULTA] < 0 ||
        dados->estado.estoque_disponivel[VACINA] < 0 ||
        dados->estado.estoque_reservado[CONSULTA] < 0 ||
        dados->estado.estoque_reservado[VACINA] < 0) {
        errno = EINVAL;
        return -1;
    }

    for (size_t indice = 0; indice < dados->quantidade_historico; ++indice) {
        const struct transacao_municipal *transacao = &dados->historico[indice];
        uint32_t sequencia = (uint32_t)indice + 1u;

        if (transacao->id_transacao !=
                make_transaction_id(municipio_global, sequencia) ||
            transacao->servico >= SERVICE_COUNT ||
            transacao->situacao > TRANSACAO_REJEITADA ||
            !validar_id_usuario(transacao->id_usuario)) {
            errno = EINVAL;
            return -1;
        }
        if (transacao->situacao != TRANSACAO_PENDENTE)
            continue;
        if (indice_fila >= dados->quantidade_fila ||
            dados->fila[indice_fila] != transacao->id_transacao ||
            reservas[transacao->servico] == INT64_MAX) {
            errno = EINVAL;
            return -1;
        }
        ++reservas[transacao->servico];
        ++indice_fila;
    }

    if (indice_fila != dados->quantidade_fila ||
        dados->estado.estoque_reservado[CONSULTA] != reservas[CONSULTA] ||
        dados->estado.estoque_reservado[VACINA] != reservas[VACINA]) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static struct transacao_municipal *localizar_transacao(
    struct dados_municipio *dados, uint32_t id_transacao)
{
    uint32_t sequencia = transaction_sequence(id_transacao);
    if (sequencia > 0u && sequencia <= dados->quantidade_historico &&
        dados->historico[sequencia - 1u].id_transacao == id_transacao)
        return &dados->historico[sequencia - 1u];
    return NULL;
}

static pthread_mutex_t mutex_dados = PTHREAD_MUTEX_INITIALIZER;
static atomic_int encerrando;
static struct {
    struct dados_municipio *dados;
    const char *caminho;
    uint16_t municipio;
    pid_t pid_estado;
} contexto_rpc;

static void solicitar_encerramento(int sinal)
{
    (void)sinal;
    encerrando = 1;
}

static int enviar_requisicao(uint8_t codigo_estado,
                             const struct transacao_municipal *transacao,
                             uint16_t municipio_global)
{
    uint8_t corpo[15], resposta[7];
    write_u32(corpo, transacao->id_transacao);
    write_u64(corpo + 4, transacao->id_usuario);
    corpo[12] = transacao->servico;
    write_u16(corpo + 13, municipio_global);
    if (rpc_chamar(RPC_PROGRAMA_ESTADO(codigo_estado), MSG_MUNI_SERVICE,
                   corpo, sizeof(corpo), resposta, sizeof(resposta), 5u) < 0)
        return -1;
    if (read_u32(resposta) != transacao->id_transacao ||
        resposta[4] > TRANSACAO_REJEITADA) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

static int aplicar_estoques(uint16_t municipio_global,
                            const struct frame *requisicao,
                            struct dados_municipio *dados,
                            const char *caminho_estoque,
                            uint8_t confirmacao[11])
{
    uint64_t id_ciclo;
    uint64_t estoque_consultas;
    uint64_t estoque_vacinas;
    uint16_t municipio_recebedor;

    if (requisicao->length != 42u) {
        errno = EPROTO;
        return -1;
    }
    municipio_recebedor = read_u16(requisicao->body);
    id_ciclo = read_u64(requisicao->body + 34);
    estoque_consultas = read_u64(requisicao->body + 2);
    estoque_vacinas = read_u64(requisicao->body + 10);
    if (municipio_recebedor != municipio_global || id_ciclo == 0u ||
        id_ciclo < dados->estado.ultimo_ciclo_aplicado ||
        estoque_consultas > INT64_MAX || estoque_vacinas > INT64_MAX) {
        errno = EPROTO;
        return -1;
    }
    if (id_ciclo > dados->estado.ultimo_ciclo_aplicado) {
        struct cabecalho_arquivo anterior = dados->estado;
        dados->estado.estoque_disponivel[CONSULTA] =
            (int64_t)estoque_consultas;
        dados->estado.estoque_disponivel[VACINA] =
            (int64_t)estoque_vacinas;
        dados->estado.obrigacoes_pendentes[CONSULTA] =
            read_u64(requisicao->body + 18);
        dados->estado.obrigacoes_pendentes[VACINA] =
            read_u64(requisicao->body + 26);
        dados->estado.ultimo_ciclo_aplicado = id_ciclo;
        if (salvar_dados(caminho_estoque, dados) < 0) {
            dados->estado = anterior;
            return -1;
        }
        printf("[Município %u] estoques atualizados: %" PRId64
               " consultas, %" PRId64 " vacinas.\n",
               municipio_global,
               dados->estado.estoque_disponivel[CONSULTA],
               dados->estado.estoque_disponivel[VACINA]);
        fflush(stdout);
    }
    write_u16(confirmacao, municipio_global);
    confirmacao[2] = 1u;
    write_u64(confirmacao + 3, id_ciclo);
    return 0;
}

static int atender_rpc_municipio(uint32_t procedimento,
                                  const uint8_t *pedido, uint32_t tamanho,
                                  uint8_t *resposta, uint32_t *tamanho_resposta)
{
    struct frame mensagem = {(uint8_t)procedimento, tamanho, (uint8_t *)pedido};
    int resultado;
    if (procedimento != MSG_STATE_MUNI_ALLOCATION)
        return -1;
    pthread_mutex_lock(&mutex_dados);
    resultado = aplicar_estoques(contexto_rpc.municipio, &mensagem,
                                 contexto_rpc.dados, contexto_rpc.caminho,
                                 resposta);
    pthread_mutex_unlock(&mutex_dados);
    *tamanho_resposta = 11u;
    return resultado;
}

static void *servir_rpc(void *argumento)
{
    (void)argumento;
    while (!encerrando) {
        if (getppid() != contexto_rpc.pid_estado) {
            encerrando = 1;
            break;
        }
        struct pollfd evento = {rpc_descritor(), POLLIN, 0};
        int resultado = poll(&evento, 1u, 100);
        if (resultado > 0 && (evento.revents & POLLIN) != 0)
            rpc_atender();
        else if (resultado < 0 && errno != EINTR) {
            perror("Falha no poll do servidor RPC municipal");
            encerrando = 1;
            break;
        }
    }
    return NULL;
}

static int receber_resposta_transacao(
    uint8_t codigo_estado, uint32_t id_transacao, uint8_t *situacao,
    uint16_t *motivo_rejeicao,
    uint16_t municipio_global)
{
    uint8_t corpo[6], resposta[7];
    write_u32(corpo, id_transacao);
    write_u16(corpo + 4, municipio_global);
    if (rpc_chamar(RPC_PROGRAMA_ESTADO(codigo_estado), MSG_MUNI_STATUS_REQUEST,
                   corpo, sizeof(corpo), resposta, sizeof(resposta), 5u) < 0)
        return -1;
    if (read_u32(resposta) != id_transacao || resposta[4] > TRANSACAO_REJEITADA) {
        errno = EPROTO;
        return -1;
    }
    *situacao = resposta[4];
    *motivo_rejeicao = read_u16(resposta + 5);
    return 0;
}

static int concluir_transacao(struct dados_municipio *dados,
                              uint32_t id_transacao,
                              uint8_t situacao, uint16_t motivo_rejeicao,
                              const char *caminho_estoque)
{
    struct transacao_municipal *transacao =
        localizar_transacao(dados, id_transacao);

    if (transacao == NULL || transacao->situacao != TRANSACAO_PENDENTE)
        return 0;
    if (situacao == TRANSACAO_PENDENTE)
        return 0;
    if (transacao->servico >= SERVICE_COUNT ||
        dados->estado.estoque_reservado[transacao->servico] <= 0) {
        errno = EINVAL;
        return -1;
    }
    if (dados->quantidade_fila == 0u || dados->fila[0] != id_transacao) {
        errno = EINVAL;
        return -1;
    }
    if (situacao == TRANSACAO_CONCLUIDA)
        --dados->estado.estoque_disponivel[transacao->servico];
    --dados->estado.estoque_reservado[transacao->servico];
    transacao->situacao = situacao;
    transacao->motivo_rejeicao = motivo_rejeicao;
    memmove(dados->fila, dados->fila + 1u,
            (dados->quantidade_fila - 1u) * sizeof(*dados->fila));
    --dados->quantidade_fila;
    return salvar_dados(caminho_estoque, dados);
}

static int processar_linha_csv(
    uint8_t codigo_estado, uint16_t municipio_global,
    struct dados_municipio *dados, const char *caminho_estoque,
    char *linha, uint64_t numero_linha)
{
    char *separador;
    char *texto_id;
    char *fim_id;
    char *texto_servico;
    unsigned long long id_convertido;
    enum servico servico;
    struct transacao_municipal transacao;

    if (numero_linha <= dados->estado.ultima_linha_csv)
        return 0;
    texto_id = aparar_espacos(linha);
    if (*texto_id == '\0' || *texto_id == '#')
        goto salvar_linha;
    separador = strchr(texto_id, ',');
    if (separador == NULL) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64
                " sem vírgula.\n", municipio_global, numero_linha);
        goto salvar_linha;
    }
    *separador = '\0';
    texto_id = aparar_espacos(texto_id);
    texto_servico = aparar_espacos(separador + 1);
    if (strchr(texto_servico, ',') != NULL) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64
                " possui colunas extras.\n", municipio_global, numero_linha);
        goto salvar_linha;
    }
    if (strcmp(texto_id, "user_id") == 0)
        goto salvar_linha;
    errno = 0;
    id_convertido = strtoull(texto_id, &fim_id, 10);
    if (errno == ERANGE || texto_id[0] == '-' || texto_id[0] == '\0' || *fim_id != '\0' ||
        interpretar_servico(texto_servico, &servico) < 0 ||
        !validar_id_usuario((uint64_t)id_convertido)) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64
                " inválida.\n", municipio_global, numero_linha);
        goto salvar_linha;
    }
    if (dados->estado.estoque_disponivel[servico] -
            dados->estado.estoque_reservado[servico] <= 0) {
        printf("[Estado %u, município %u] %s indisponível para o usuário %"
               PRIu64 ".\n", codigo_estado, municipio_global,
               nome_servico(servico),
               (uint64_t)id_convertido);
        goto registrar_linha_consumida;
    }
    if (dados->estado.sequencia_transacoes == TRANSACTION_SEQUENCE_MASK) {
        errno = EOVERFLOW;
        return -1;
    }
    if (reservar_historico(dados) < 0 || reservar_fila(dados) < 0)
        return -1;
    ++dados->estado.sequencia_transacoes;
    transacao.id_transacao = make_transaction_id(
        municipio_global, dados->estado.sequencia_transacoes);
    transacao.id_usuario = (uint64_t)id_convertido;
    transacao.servico = (uint8_t)servico;
    transacao.situacao = TRANSACAO_PENDENTE;
    transacao.motivo_rejeicao = 0u;
    dados->historico[dados->quantidade_historico++] = transacao;
    dados->fila[dados->quantidade_fila++] = transacao.id_transacao;
    ++dados->estado.estoque_reservado[servico];

registrar_linha_consumida:
    dados->estado.ultima_linha_csv = numero_linha;
    if (salvar_dados(caminho_estoque, dados) < 0)
        return -1;
    printf("[Município %u] usuário %" PRIu64
           ", Estado de origem %u, município de origem %u.\n",
           municipio_global, numero_linha, (uint64_t)id_convertido,
           user_state_id(id_convertido), user_municipality_id(id_convertido));
    return 0;

salvar_linha:
    dados->estado.ultima_linha_csv = numero_linha;
    return salvar_dados(caminho_estoque, dados);
}

static int consumir_csv(uint8_t codigo_estado,
                        uint16_t municipio_global,
                        struct dados_municipio *dados,
                        const char *caminho_csv,
                        const char *caminho_estoque)
{
    FILE *arquivo;
    char *linha = NULL;
    size_t capacidade = 0u;
    uint64_t numero_linha = 0;
    ssize_t tamanho;

    arquivo = fopen(caminho_csv, "r");
    if (arquivo == NULL)
        return errno == ENOENT ? 0 : -1;
    while ((tamanho = getline(&linha, &capacidade, arquivo)) >= 0) {
        ++numero_linha;
        if (processar_linha_csv(codigo_estado,
                                municipio_global, dados, caminho_estoque,
                                linha, numero_linha) < 0) {
            free(linha);
            fclose(arquivo);
            return -1;
        }
    }
    if (ferror(arquivo)) {
        free(linha);
        fclose(arquivo);
        return -1;
    }
    free(linha);
    fclose(arquivo);
    return 0;
}

static int reenviar_pendentes(uint8_t codigo_estado, uint16_t municipio_global,
                              struct dados_municipio *dados)
{
    size_t indice;

    for (indice = 0; indice < dados->quantidade_fila; ++indice) {
        struct transacao_municipal *transacao =
            localizar_transacao(dados, dados->fila[indice]);
        if (transacao == NULL) {
            errno = EINVAL;
            return -1;
        }
        while (!encerrando &&
               enviar_requisicao(codigo_estado, transacao, municipio_global) < 0) {
            struct timespec espera = {1, 0};
            (void)nanosleep(&espera, NULL);
        }
    }
    return 0;
}

static int acompanhar_pendentes(uint8_t codigo_estado,
                                 uint16_t municipio_global,
                                 struct dados_municipio *dados,
                                 const char *caminho_estoque)
{
    while (!encerrando && dados->quantidade_fila > 0u) {
        uint32_t id_transacao = dados->fila[0];
        uint8_t situacao = TRANSACAO_PENDENTE;
        uint16_t motivo_rejeicao = 0u;
        if (receber_resposta_transacao(
                codigo_estado, id_transacao, &situacao, &motivo_rejeicao, municipio_global) < 0) {
            struct timespec espera = {1, 0};
            (void)nanosleep(&espera, NULL);
            continue;
        }
        if (situacao != TRANSACAO_PENDENTE) {
            int resultado;
            pthread_mutex_lock(&mutex_dados);
            resultado = concluir_transacao(dados, id_transacao, situacao,
                                           motivo_rejeicao, caminho_estoque);
            pthread_mutex_unlock(&mutex_dados);
            if (resultado < 0)
                return -1;
            continue;
        }
        if (dados->quantidade_fila == 0u)
            break;
        {
            struct timespec espera = {1, 0};
            while (nanosleep(&espera, &espera) < 0 && errno == EINTR)
                ;
        }
    }
    return 0;
}

int executar_municipio(int canal_pronto, uint8_t codigo_estado,
                       uint16_t codigo_municipio, pid_t pid_estado,
                       const char *caminho_csv,
                       const char *caminho_estoque)
{
    struct dados_municipio dados;
    struct sigaction acao = {0};
    pthread_t thread_rpc;
    uint8_t pronto = 1u;
    int resultado;

    acao.sa_handler = solicitar_encerramento;
    sigemptyset(&acao.sa_mask);
    (void)sigaction(SIGTERM, &acao, NULL);
    (void)sigaction(SIGINT, &acao, NULL);
    if (carregar_dados(caminho_estoque, codigo_municipio, &dados) < 0) {
        perror("Não foi possível carregar os dados municipais");
        close(canal_pronto);
        return 1;
    }
    printf("[Município %u] estoque inicial: %" PRId64 " consultas, %" PRId64 " vacinas.\n",
           codigo_municipio, dados.estado.estoque_disponivel[CONSULTA],
           dados.estado.estoque_disponivel[VACINA]);
    fflush(stdout);
    contexto_rpc.dados = &dados;
    contexto_rpc.caminho = caminho_estoque;
    contexto_rpc.municipio = codigo_municipio;
    contexto_rpc.pid_estado = pid_estado;
    if (rpc_iniciar(RPC_PROGRAMA_MUNICIPIO(codigo_municipio),
                     atender_rpc_municipio) < 0) {
        perror("Não foi possível registrar RPC municipal; verifique o rpcbind");
        close(canal_pronto);
        liberar_dados(&dados);
        return 1;
    }
    resultado = pthread_create(&thread_rpc, NULL, servir_rpc, NULL);
    if (resultado != 0) {
        errno = resultado;
        perror("Não foi possível iniciar o atendimento RPC municipal");
        close(canal_pronto);
        rpc_encerrar();
        liberar_dados(&dados);
        return 1;
    }
    if (write(canal_pronto, &pronto, 1u) != 1)
        encerrando = 1;
    close(canal_pronto);
    pthread_mutex_lock(&mutex_dados);
    resultado = consumir_csv(codigo_estado, codigo_municipio, &dados,
                             caminho_csv, caminho_estoque);
    pthread_mutex_unlock(&mutex_dados);
    if (resultado == 0)
        resultado = reenviar_pendentes(codigo_estado, codigo_municipio, &dados);
    if (resultado == 0)
        resultado = acompanhar_pendentes(codigo_estado, codigo_municipio,
                                          &dados, caminho_estoque);
    if (resultado == 0) {
        while (!encerrando) {
            struct timespec espera = {1, 0};
            while (nanosleep(&espera, &espera) < 0 && errno == EINTR &&
                   !encerrando)
                ;
        }
    }
    if (resultado < 0) {
        perror("Falha no processamento RPC municipal");
        encerrando = 1;
    }
    (void)pthread_join(thread_rpc, NULL);
    rpc_encerrar();
    liberar_dados(&dados);
    return resultado < 0 ? 1 : 0;
}
