#include "variaveis_gerais.h"
#include "mensagens_binarias.h"
#include "municipio.h"
#include "persistencia_arquivos.h"
#include "rpc.h"
#include "socket.h"

#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORTA_ESTADO_BASE 1800u
#define TAMANHO_ENDERECO 256u
#define TEMPO_ESPERA_REDE 5

enum etapa_ciclo {
    CICLO_INATIVO = 0,
    CICLO_RELATORIO_ENVIADO = 1,
    CICLO_COMPENSACAO_RECEBIDA = 2,
    CICLO_CONCLUIDO = 3
};

struct compensacoes_municipais {
    // cada vetor tem 10 municípios por 2 serviços
    int64_t saldo_interno[MUNICIPIOS_POR_ESTADO][QUANTIDADE_SERVICOS]; // créditos e débitos dentro do estado
    // atendimentos a usuários de outros estados
    int32_t credito_externo[MUNICIPIOS_POR_ESTADO][QUANTIDADE_SERVICOS];
    // saldo devedor a abater nas próximas reposições
    int32_t obrigacoes[MUNICIPIOS_POR_ESTADO][QUANTIDADE_SERVICOS];
};

struct divida_municipal {
    uint8_t estado_origem;
    uint16_t municipio_id_global;
    uint64_t quantidade[QUANTIDADE_SERVICOS];
};

struct transmicao_estado {
    uint32_t id_transmicao;
    uint16_t municipio_prestador;
    uint64_t id_usuario;
    uint8_t servico;
    uint8_t situacao;
    uint16_t motivo_rejeicao;
};

struct dados_estado {
    int32_t dividas[TAMANHO_VETOR_DIVIDAS]; // 64 posições com valores devidos a este estado
    struct compensacoes_municipais compensacoes;
    struct divida_municipal *dividas_municipais; // pilha de débitos por id global do município de origem
    size_t quantidade_dividas_municipais;
    struct transmicao_estado *historico; // preserva pedidos e resultados pelo id de transmição
    size_t quantidade_historico;
    uint32_t *fila; // ids pendentes em ordem de chegada
    size_t quantidade_fila;
    char caminho_completo[PATH_MAX];
};

struct cabecalho_dados_estado {
    uint32_t versao;
    int32_t dividas[TAMANHO_VETOR_DIVIDAS];
    struct compensacoes_municipais compensacoes;
    uint64_t quantidade_dividas_municipais;
    uint64_t quantidade_historico;
    uint64_t quantidade_fila;
};

struct corte_mensal { // ponto de retomada da compensação
    uint32_t versao;
    uint64_t id_ciclo;
    uint8_t etapa;
    int32_t dividas[TAMANHO_VETOR_DIVIDAS];
    struct compensacoes_municipais compensacoes;
    uint64_t estoque_estado[QUANTIDADE_SERVICOS];
    uint64_t deficit_estado[QUANTIDADE_SERVICOS];
    // débitos consolidados pela federação
    int32_t debitos_municipais[MUNICIPIOS_POR_ESTADO][QUANTIDADE_SERVICOS];
    int32_t obrigacoes_novas[MUNICIPIOS_POR_ESTADO][QUANTIDADE_SERVICOS];
    uint16_t municipios_com_estoque_enviado;
    uint16_t municipios_com_confirmacao;
    char caminho[PATH_MAX];
};

struct municipio_local {
    pid_t pid;
};

static struct {
    struct dados_estado *dados;
    uint8_t codigo_estado;
} contexto_rpc;

static int converter_uint(const char *texto, unsigned long maximo, unsigned long *valor);
static int uso(const char *programa, int codigo_saida);
static int carregar_dados_estado(struct dados_estado *dados, const char *diretorio_dados, uint8_t codigo_estado);
static int registrar_na_federacao(const char *endereco_federacao, uint16_t porta_federacao, const char *endereco_bind, const char *endereco_anunciado, uint8_t codigo_estado, uint16_t porta_estado);
static int iniciar_municipios(struct municipio_local municipios[MUNICIPIOS_POR_ESTADO], uint8_t codigo_estado, int sinais, const char *diretorio_dados, const char *diretorio_csv);
static int processar_fila_transmicoes(struct dados_estado *dados, uint8_t codigo_estado, int ciclo_ativo);
static int atender_rpc_estado(uint32_t procedimento, const uint8_t *pedido, uint32_t tamanho_pedido, uint8_t *resposta, uint32_t *tamanho_resposta);
static int carregar_ciclo(struct corte_mensal *corte, const char *diretorio_dados, uint8_t codigo_estado);
static int distribuir_cotas(struct dados_estado *dados, struct corte_mensal *corte, uint8_t codigo_estado);
static int atender_federacao(struct dados_estado *dados, struct corte_mensal *corte, uint8_t codigo_estado, int descritor_federacao, const struct quadro *requisicao);
static void encerrar_municipios(struct municipio_local municipios[MUNICIPIOS_POR_ESTADO]);

int main(int argc, char *argv[]) {
    const char *endereco_bind = "0.0.0.0";
    const char *endereco_anunciado = "127.0.0.1";
    const char *endpoint_federacao = NULL;
    const char *diretorio_dados = "data";
    const char *diretorio_csv = "usuarios";
    unsigned long codigo_estado_lido = LIMITE_ESTADOS;
    unsigned long porta_estado_lida = 0ul;
    char endereco_federacao[TAMANHO_ENDERECO];
    uint16_t porta_federacao = 0u;
    int descritor_federacao = -1;
    struct municipio_local municipios[MUNICIPIOS_POR_ESTADO];
    struct dados_estado dados;
    struct corte_mensal corte;
    time_t proxima_tentativa = 0;
    unsigned int indice;

    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice) {
        municipios[indice].pid = -1;
    }
    memset(&corte, 0, sizeof(corte));
    static const struct option opcoes[] = { {"id", required_argument, NULL, 'i'}, {"port", required_argument, NULL, 'p'}, {"federacao", required_argument, NULL, 'f'}, {"bind", required_argument, NULL, 'b'}, {"anunciar", required_argument, NULL, 'a'}, {"data-dir", required_argument, NULL, 'd'}, {"csv-dir", required_argument, NULL, 'c'}, {"help", no_argument, NULL, 'h'}, {NULL, 0, NULL, 0} };
    int opcao;
    opterr = 0;
    while ((opcao = getopt_long(argc, argv, "+", opcoes, NULL)) != -1) {
        if (opcao == 'i') {
            if (converter_uint(optarg, LIMITE_ESTADOS - 1u, &codigo_estado_lido) < 0)
                return uso(argv[0], 2);
        } else if (opcao == 'p') {
            if (converter_uint(optarg, 65535ul, &porta_estado_lida) < 0 || porta_estado_lida == 0ul)
                return uso(argv[0], 2);
        } else if (opcao == 'f') {
            endpoint_federacao = optarg;
        } else if (opcao == 'b') {
            endereco_bind = optarg;
        } else if (opcao == 'a') {
            endereco_anunciado = optarg;
        } else if (opcao == 'd') {
            diretorio_dados = optarg;
        } else if (opcao == 'c') {
            diretorio_csv = optarg;
        } else if (opcao == 'h') {
            return uso(argv[0], 0);
        } else {
            return uso(argv[0], 2);
        }
    }
    if (optind != argc || codigo_estado_lido >= LIMITE_ESTADOS || endpoint_federacao == NULL)
        return uso(argv[0], 2);
    if (separar_endereco_e_porta(endpoint_federacao, endereco_federacao, sizeof(endereco_federacao), &porta_federacao) < 0)
        return uso(argv[0], 2);
    if (porta_estado_lida == 0ul)
        porta_estado_lida = PORTA_ESTADO_BASE + codigo_estado_lido;

    (void)signal(SIGPIPE, SIG_IGN); // deixa a escrita sinalizar falha pelo retorno

    if (carregar_dados_estado(&dados, diretorio_dados, (uint8_t)codigo_estado_lido) < 0) {
        perror("Não foi possível carregar os dados do Estado");
        return 1;
    }
    if (carregar_ciclo(&corte, diretorio_dados, (uint8_t)codigo_estado_lido) < 0) {
        perror("Não foi possível carregar o ciclo mensal do Estado");
        return 1;
    }
    if (corte.etapa == CICLO_COMPENSACAO_RECEBIDA) {
        // conserva os bits confirmados e libera os demais para reenvio
        corte.municipios_com_estoque_enviado &= corte.municipios_com_confirmacao;
        if (salvar_arquivo(corte.caminho, &corte, sizeof(corte)) < 0) {
            perror("Não foi possível retomar os envios municipais");
            return 1;
        }
    }
    int sinais = abrir_sinais_encerramento();
    if (sinais < 0) {
        perror("Não foi possível monitorar os sinais do Estado");
        return 1;
    }
    contexto_rpc.dados = &dados;
    contexto_rpc.codigo_estado = (uint8_t)codigo_estado_lido;
    if (rpc_iniciar(RPC_PROGRAMA_ESTADO(codigo_estado_lido), atender_rpc_estado) < 0) {
        perror("Não foi possível registrar RPC do Estado; verifique o rpcbind");
        close(sinais);
        return 1;
    }
    if (iniciar_municipios(municipios, (uint8_t)codigo_estado_lido, sinais, diretorio_dados, diretorio_csv) < 0) {
        perror("Não foi possível iniciar os Municípios");
        encerrar_municipios(municipios);
        rpc_encerrar();
        close(sinais);
        return 1;
    }
    if (corte.etapa == CICLO_COMPENSACAO_RECEBIDA && distribuir_cotas(&dados, &corte, (uint8_t)codigo_estado_lido) < 0) {
        perror("Não foi possível retomar a distribuição municipal");
    } else if ((corte.etapa == CICLO_INATIVO || corte.etapa == CICLO_CONCLUIDO) && processar_fila_transmicoes(&dados, (uint8_t)codigo_estado_lido, 0) < 0) {
        perror("Não foi possível retomar a fila municipal");
    }

    printf("Estado %lu em %s:%lu com %u Municípios.\n", codigo_estado_lido, endereco_bind, porta_estado_lida, MUNICIPIOS_POR_ESTADO);
    fflush(stdout);
    for (;;) {
        int resultado;
        if (corte.etapa == CICLO_COMPENSACAO_RECEBIDA && distribuir_cotas(&dados, &corte, (uint8_t)codigo_estado_lido) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            perror("A distribuição municipal continua pendente");
        }

        if (descritor_federacao < 0 && time(NULL) >= proxima_tentativa) {
            descritor_federacao = registrar_na_federacao(endereco_federacao, porta_federacao, endereco_bind, endereco_anunciado, (uint8_t)codigo_estado_lido, (uint16_t)porta_estado_lida);
            proxima_tentativa = time(NULL) + 10;
        }
        if ((corte.etapa == CICLO_INATIVO || corte.etapa == CICLO_CONCLUIDO) && processar_fila_transmicoes(&dados, (uint8_t)codigo_estado_lido, 0) < 0)
            perror("Não foi possível processar a fila municipal");
        // mensagens da federação, chamadas municipais e sinais
        struct pollfd descritores[] = { {descritor_federacao, POLLIN, 0}, {rpc_descritor(), POLLIN, 0}, {sinais, POLLIN, 0} };
        resultado = poll(descritores, 3u, 1000);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (resultado <= 0)
            continue;
        if (descritores[2].revents != 0) // sinal pronto para encerrar
            break;
        int falhou = (descritores[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0;
        if (!falhou && (descritores[0].revents & POLLIN) != 0) {
            struct quadro requisicao;
            int recebido = receber_quadro(descritor_federacao, &requisicao);
            falhou = recebido != 1 || atender_federacao(&dados, &corte, (uint8_t)codigo_estado_lido, descritor_federacao, &requisicao) < 0;
            if (recebido == 1)
                liberar_quadro(&requisicao);
        }
        if (falhou) {
            close(descritor_federacao);
            descritor_federacao = -1;
            proxima_tentativa = time(NULL) + 10;
        }
        if ((descritores[1].revents & POLLIN) != 0)
            rpc_atender();
    }

    if (descritor_federacao >= 0)
        close(descritor_federacao);
    encerrar_municipios(municipios);
    rpc_encerrar();
    close(sinais);
    return 0;
}

static int comparar_transmicoes(const void *primeira, const void *segunda) {
    uint32_t a = ((const struct transmicao_estado *)primeira)->id_transmicao;
    uint32_t b = ((const struct transmicao_estado *)segunda)->id_transmicao;
    return (a > b) - (a < b);
}

static int converter_uint(const char *texto, unsigned long maximo, unsigned long *valor) {
    char *fim;
    unsigned long convertido;

    errno = 0;
    convertido = strtoul(texto, &fim, 10);
    if (errno != 0 || texto[0] == '\0' || *fim != '\0' || convertido > maximo)
        return -1;
    *valor = convertido;
    return 0;
}

static int uso(const char *programa, int codigo_saida) {
    fprintf(stderr, "Uso: %s --id ID --federacao HOST:PORTA [opções]\n" "  --port PORTA          porta TCP deste Estado " "(padrão: 1800 + ID)\n" "  --bind ENDERECO       endereço local (padrão: 0.0.0.0)\n" "  --anunciar ENDERECO   endereço informado à Federação " "(padrão: 127.0.0.1)\n" "  --data-dir DIRETORIO  persistência (padrão: data)\n" "  --csv-dir DIRETORIO   CSVs de entrada (padrão: usuarios)\n", programa);
    return codigo_saida;
}

static int salvar_dados_completos(const struct dados_estado *dados) {
    struct cabecalho_dados_estado cabecalho = {0};
    cabecalho.versao = 3u;
    memcpy(cabecalho.dividas, dados->dividas, sizeof(cabecalho.dividas));
    cabecalho.compensacoes = dados->compensacoes;
    cabecalho.quantidade_dividas_municipais = dados->quantidade_dividas_municipais;
    cabecalho.quantidade_historico = dados->quantidade_historico;
    cabecalho.quantidade_fila = dados->quantidade_fila;
    struct arquivo colecoes[] = { {&cabecalho.quantidade_dividas_municipais, sizeof(*dados->dividas_municipais), dados->dividas_municipais}, {&cabecalho.quantidade_historico, sizeof(*dados->historico), dados->historico}, {&cabecalho.quantidade_fila, sizeof(*dados->fila), dados->fila} };
    return salvar_colecoes(dados->caminho_completo, &cabecalho, sizeof(cabecalho), colecoes, 3u);
}

static int carregar_dados_completos(const char *caminho, struct dados_estado *dados) {
    struct cabecalho_dados_estado cabecalho = {0};
    cabecalho.versao = 3u;
    struct arquivo colecoes[] = { {&cabecalho.quantidade_dividas_municipais, sizeof(*dados->dividas_municipais), NULL}, {&cabecalho.quantidade_historico, sizeof(*dados->historico), NULL}, {&cabecalho.quantidade_fila, sizeof(*dados->fila), NULL} };
    int resultado = carregar_colecoes(caminho, &cabecalho, sizeof(cabecalho), 1, colecoes, 3u);
    if (resultado != 1)
        return resultado;
    memcpy(dados->dividas, cabecalho.dividas, sizeof(dados->dividas));
    dados->compensacoes = cabecalho.compensacoes;
    dados->quantidade_dividas_municipais = (size_t)cabecalho.quantidade_dividas_municipais;
    dados->quantidade_historico = (size_t)cabecalho.quantidade_historico;
    dados->quantidade_fila = (size_t)cabecalho.quantidade_fila;
    dados->dividas_municipais = colecoes[0].registros;
    dados->historico = colecoes[1].registros;
    dados->fila = colecoes[2].registros;
    if (dados->quantidade_historico > 0u)
        qsort(dados->historico, dados->quantidade_historico, sizeof(*dados->historico), comparar_transmicoes);
    return 1;
}

static int restaurar_dados_completos(struct dados_estado *dados) {
    free(dados->dividas_municipais);
    free(dados->historico);
    free(dados->fila);
    dados->dividas_municipais = NULL;
    dados->historico = NULL;
    dados->fila = NULL;
    dados->quantidade_dividas_municipais = 0u;
    dados->quantidade_historico = 0u;
    dados->quantidade_fila = 0u;
    memset(dados->dividas, 0, sizeof(dados->dividas));
    memset(&dados->compensacoes, 0, sizeof(dados->compensacoes));
    if (carregar_dados_completos(dados->caminho_completo, dados) != 1) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int carregar_dados_estado(struct dados_estado *dados, const char *diretorio_dados, uint8_t codigo_estado) {
    char diretorio_estado[PATH_MAX];
    int resultado;

    memset(dados, 0, sizeof(*dados));
    if (snprintf(diretorio_estado, sizeof(diretorio_estado), "%s/estado_%u", diretorio_dados, (unsigned int)codigo_estado) >= (int)sizeof(diretorio_estado) || snprintf(dados->caminho_completo, sizeof(dados->caminho_completo), "%s/dados_estado.bin", diretorio_estado) >= (int)sizeof(dados->caminho_completo)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (criar_diretorio(diretorio_estado) < 0)
        return -1;

    resultado = carregar_dados_completos(dados->caminho_completo, dados);
    if (resultado < 0)
        return -1;
    return resultado == 1 ? 0 : salvar_dados_completos(dados);
}

static int registrar_na_federacao(const char *endereco_federacao, uint16_t porta_federacao, const char *endereco_bind, const char *endereco_anunciado, uint8_t codigo_estado, uint16_t porta_estado) {
    uint8_t corpo[4u + TAMANHO_ENDERECO];
    size_t tamanho_endereco = strlen(endereco_anunciado);
    struct timeval limite;
    struct quadro resposta;
    int descritor;
    int recebido;

    if (tamanho_endereco == 0u || tamanho_endereco >= TAMANHO_ENDERECO) {
        errno = ENAMETOOLONG;
        return -1;
    }
    descritor = conectar_tcp(endereco_federacao, porta_federacao, endereco_bind, porta_estado);
    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE; // limita a espera pelo cadastro
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite, sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite, sizeof(limite));

    corpo[0] = codigo_estado; // monta a identificação anunciada à federação
    escrever_u16(corpo + 1, porta_estado);
    corpo[3] = (uint8_t)tamanho_endereco;
    memcpy(corpo + 4, endereco_anunciado, tamanho_endereco);
    if (enviar_quadro(descritor, MSG_CADASTRO_ESTADO, corpo, (uint32_t)(4u + tamanho_endereco)) < 0) {
        close(descritor);
        return -1;
    }
    recebido = receber_quadro(descritor, &resposta);
    if (recebido != 1 || resposta.tipo != MSG_CONFIRMACAO_CADASTRO || resposta.tamanho != 1u || resposta.corpo[0] != 1u) {
        if (recebido == 1)
            liberar_quadro(&resposta);
        close(descritor);
        errno = EPROTO;
        return -1;
    }
    liberar_quadro(&resposta);
    return descritor;
}

static int iniciar_municipios(struct municipio_local municipios[MUNICIPIOS_POR_ESTADO], uint8_t codigo_estado, int sinais, const char *diretorio_dados, const char *diretorio_csv) {
    char diretorio_municipios[PATH_MAX];
    pid_t pid_estado = getpid();
    uint16_t porta_rpc_estado = rpc_porta();
    unsigned int indice;

    if (snprintf(diretorio_municipios, sizeof(diretorio_municipios), "%s/municipios", diretorio_dados) >= (int)sizeof(diretorio_municipios)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (criar_diretorio(diretorio_municipios) < 0)
        return -1;
    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice) {
        int canal_pronto[2];
        uint16_t codigo_municipio = (uint16_t)(codigo_estado * MUNICIPIOS_POR_ESTADO + indice);
        char caminho_csv[PATH_MAX];
        char caminho_estoque[PATH_MAX];
        uint8_t pronto = 0u;
        ssize_t recebido;
        pid_t pid;

        if (snprintf(caminho_csv, sizeof(caminho_csv), "%s/municipio_%u.csv", diretorio_csv, (unsigned int)codigo_municipio) >= (int)sizeof(caminho_csv) || snprintf(caminho_estoque, sizeof(caminho_estoque), "%s/municipio_%u.bin", diretorio_municipios, (unsigned int)codigo_municipio) >= (int)sizeof(caminho_estoque)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        if (pipe(canal_pronto) < 0) // canal para avisar que o rpc está pronto
            return -1;
        pid = fork(); // executa cada município em processo próprio
        if (pid == 0) {
            int resultado;
            close(canal_pronto[0]);
            close(sinais);
            rpc_fechar_copia(); // preserva o registro rpc do estado
            resultado = executar_municipio(canal_pronto[1], codigo_estado, porta_rpc_estado, codigo_municipio, pid_estado, caminho_csv, caminho_estoque);
            _exit(resultado);
        }
        close(canal_pronto[1]);
        if (pid < 0) {
            close(canal_pronto[0]);
            return -1;
        }
        municipios[indice].pid = pid;
        do {
            recebido = read(canal_pronto[0], &pronto, 1u); // aguarda a abertura do serviço municipal
        } while (recebido < 0 && errno == EINTR);
        close(canal_pronto[0]);
        if (recebido != 1 || pronto != 1u) {
            errno = EIO;
            return -1;
        }
        printf("Município %u registrado no rpcbind.\n", codigo_municipio);
    }
    return 0;
}

static int validar_origem(uint64_t id_usuario, uint8_t *estado_origem, uint16_t *municipio_origem) {
    *estado_origem = estado_usuario(id_usuario);
    *municipio_origem = municipio_usuario(id_usuario);
    return *municipio_origem < LIMITE_MUNICIPIOS && *municipio_origem / MUNICIPIOS_POR_ESTADO == *estado_origem;
}

static int indice_municipio_local(uint16_t municipio_id_global, uint8_t codigo_estado, unsigned int *indice) {
    unsigned int primeiro = (unsigned int)codigo_estado * MUNICIPIOS_POR_ESTADO;
    if (municipio_id_global < primeiro || municipio_id_global >= primeiro + MUNICIPIOS_POR_ESTADO)
        return -1;
    *indice = (unsigned int)municipio_id_global - primeiro; // converte id global em índice dos vetores
    return 0;
}

static int adicionar_divida_municipal(struct dados_estado *dados, uint8_t estado_origem, uint16_t municipio_origem, unsigned int servico) {
    size_t indice;
    struct divida_municipal *novas_dividas;

    for (indice = 0; indice < dados->quantidade_dividas_municipais; ++indice) {
        struct divida_municipal *divida = &dados->dividas_municipais[indice];
        if (divida->estado_origem == estado_origem && divida->municipio_id_global == municipio_origem) {
            if (divida->quantidade[servico] == UINT64_MAX) {
                errno = ERANGE;
                return -1;
            }
            ++divida->quantidade[servico];
            return 0;
        }
    }
    if (dados->quantidade_dividas_municipais == SIZE_MAX / sizeof(*novas_dividas)) {
        errno = EOVERFLOW;
        return -1;
    }
    novas_dividas = realloc(dados->dividas_municipais, (dados->quantidade_dividas_municipais + 1u) * sizeof(*novas_dividas));
    if (novas_dividas == NULL)
        return -1;
    dados->dividas_municipais = novas_dividas;
    memset(&dados->dividas_municipais[dados->quantidade_dividas_municipais], 0, sizeof(*novas_dividas));
    dados->dividas_municipais[dados->quantidade_dividas_municipais].estado_origem = estado_origem;
    dados->dividas_municipais[dados->quantidade_dividas_municipais] .municipio_id_global = municipio_origem;
    dados->dividas_municipais[dados->quantidade_dividas_municipais] .quantidade[servico] = 1u;
    ++dados->quantidade_dividas_municipais;
    return 0;
}

static size_t indice_transmicao_estado(const struct dados_estado *dados, uint32_t id_transmicao) {
    size_t inicio = 0u, fim = dados->quantidade_historico;
    while (inicio < fim) {
        size_t meio = inicio + (fim - inicio) / 2u;
        if (dados->historico[meio].id_transmicao < id_transmicao)
            inicio = meio + 1u;
        else
            fim = meio;
    }
    return inicio;
}

static struct transmicao_estado *localizar_transmicao_estado(struct dados_estado *dados, uint32_t id_transmicao) {
    size_t indice = indice_transmicao_estado(dados, id_transmicao);
    if (indice < dados->quantidade_historico && dados->historico[indice].id_transmicao == id_transmicao)
        return &dados->historico[indice];
    return NULL;
}

static int enfileirar_transmicao(struct dados_estado *dados, uint32_t id_transmicao) {
    uint32_t *nova_fila;
    if (dados->quantidade_fila == SIZE_MAX / sizeof(*nova_fila)) {
        errno = EOVERFLOW;
        return -1;
    }
    nova_fila = realloc(dados->fila, (dados->quantidade_fila + 1u) * sizeof(*nova_fila));
    if (nova_fila == NULL)
        return -1;
    dados->fila = nova_fila;
    dados->fila[dados->quantidade_fila++] = id_transmicao;
    return 0;
}

static int registrar_atendimento(struct dados_estado *dados, uint8_t codigo_estado, uint16_t codigo_municipio_servidor, uint64_t id_usuario, enum servico tipo_servico) {
    uint8_t estado_origem;
    uint16_t municipio_origem;
    unsigned int servico = (unsigned int)tipo_servico;
    unsigned int indice_servidor;
    unsigned int indice_origem;
    unsigned int posicao;

    if (servico >= QUANTIDADE_SERVICOS || indice_municipio_local(codigo_municipio_servidor, codigo_estado, &indice_servidor) < 0 || !validar_origem(id_usuario, &estado_origem, &municipio_origem)) {
        errno = EINVAL;
        return -1;
    }
    // atendimento no município de origem dispensa compensação
    if (estado_origem == codigo_estado && municipio_origem == codigo_municipio_servidor)
        return 0;

    if (estado_origem == codigo_estado) {
        if (indice_municipio_local(municipio_origem, codigo_estado, &indice_origem) < 0 || dados->compensacoes.saldo_interno[indice_servidor][servico] == INT64_MAX || dados->compensacoes.saldo_interno[indice_origem][servico] == INT64_MIN) {
            errno = ERANGE;
            return -1;
        }
        ++dados->compensacoes.saldo_interno[indice_servidor][servico]; // credita o prestador do mesmo estado
        --dados->compensacoes.saldo_interno[indice_origem][servico]; // debita o município de origem
        return 0;
    }

    posicao = indice_divida(estado_origem, tipo_servico);
    if (dados->dividas[posicao] == INT32_MAX || dados->compensacoes.credito_externo[indice_servidor][servico] == INT32_MAX) {
        errno = ERANGE;
        return -1;
    }
    // detalha a dívida pelo município de origem
    if (adicionar_divida_municipal(dados, estado_origem, municipio_origem, servico) < 0)
        return -1;
    ++dados->dividas[posicao]; // acumula o débito do estado de origem
    ++dados->compensacoes.credito_externo[indice_servidor][servico]; // credita o município prestador
    return 0;
}

static int processar_fila_transmicoes(struct dados_estado *dados, uint8_t codigo_estado, int ciclo_ativo) {
    while (!ciclo_ativo && dados->quantidade_fila > 0u) { // processa a fila fifo fora da compensação
        uint32_t id_transmicao = dados->fila[0];
        struct transmicao_estado *transmicao = localizar_transmicao_estado(dados, id_transmicao);
        if (transmicao == NULL) {
            errno = EINVAL;
            return -1;
        }
        if (registrar_atendimento(dados, codigo_estado, transmicao->municipio_prestador, transmicao->id_usuario, (enum servico)transmicao->servico) == 0) {
            transmicao->situacao = TRANSMICAO_CONCLUIDA;
            transmicao->motivo_rejeicao = 0u;
        } else {
            transmicao->situacao = TRANSMICAO_REJEITADA;
            transmicao->motivo_rejeicao = (uint16_t)errno; // guarda o motivo para a consulta
            errno = 0;
        }
        memmove(dados->fila, dados->fila + 1u, (dados->quantidade_fila - 1u) * sizeof(*dados->fila));
        --dados->quantidade_fila;
        if (salvar_dados_completos(dados) < 0) { // grava o resultado junto da fila atualizada
            (void)restaurar_dados_completos(dados);
            return -1;
        }
    }
    return 0;
}

static int finalizar_ciclo_estado(struct dados_estado *dados, struct corte_mensal *corte, uint8_t codigo_estado) {
    unsigned int indice;
    unsigned int servico;
    // liga os 10 bits dos municípios na máscara esperada
    uint16_t confirmacoes_esperadas = (uint16_t)((1u << MUNICIPIOS_POR_ESTADO) - 1u);

    // só encerra após todos confirmarem a aplicação dos estoques
    if ((corte->municipios_com_confirmacao & confirmacoes_esperadas) != confirmacoes_esperadas)
        return 0;
    // mantém as obrigações restantes para o próximo ciclo
    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice)
        for (servico = 0; servico < QUANTIDADE_SERVICOS; ++servico)
            dados->compensacoes.obrigacoes[indice][servico] = corte->obrigacoes_novas[indice][servico];
    memset(dados->dividas, 0, sizeof(dados->dividas)); // limpa os débitos do ciclo concluído
    memset(dados->compensacoes.saldo_interno, 0, sizeof(dados->compensacoes.saldo_interno));
    memset(dados->compensacoes.credito_externo, 0, sizeof(dados->compensacoes.credito_externo));
    free(dados->dividas_municipais);
    dados->dividas_municipais = NULL;
    dados->quantidade_dividas_municipais = 0u;
    if (salvar_dados_completos(dados) < 0) {
        (void)restaurar_dados_completos(dados);
        return -1;
    }
    corte->etapa = CICLO_CONCLUIDO;
    corte->municipios_com_estoque_enviado = 0u;
    corte->municipios_com_confirmacao = 0u;
    memset(corte->dividas, 0, sizeof(corte->dividas));
    memset(&corte->compensacoes, 0, sizeof(corte->compensacoes));
    memset(corte->estoque_estado, 0, sizeof(corte->estoque_estado));
    memset(corte->deficit_estado, 0, sizeof(corte->deficit_estado));
    memset(corte->debitos_municipais, 0, sizeof(corte->debitos_municipais));
    memset(corte->obrigacoes_novas, 0, sizeof(corte->obrigacoes_novas));
    if (salvar_arquivo(corte->caminho, corte, sizeof(*corte)) < 0)
        return -1;
    printf("Estado %u concluiu a compensação municipal.\n", (unsigned int)codigo_estado);
    return processar_fila_transmicoes(dados, codigo_estado, 0);
}

static int atender_municipio(struct dados_estado *dados, uint16_t codigo_municipio, const struct quadro *requisicao, uint8_t resposta[7]) {
    if (requisicao->tamanho < sizeof(uint32_t)) {
        errno = EPROTO;
        return -1;
    }
    uint32_t id_transmicao = ler_u32(requisicao->corpo);
    // descarta os 19 bits da sequência para extrair o id global
    uint16_t municipio_transmicao = (uint16_t)(id_transmicao >> BITS_SEQUENCIA_TRANSMICAO);
    if (municipio_transmicao != codigo_municipio) {
        errno = EPROTO; // id pertence a outro município
        return -1;
    }
    if (requisicao->tipo == MSG_CONSULTA_TRANSMICAO && requisicao->tamanho == 6u && ler_u16(requisicao->corpo + 4) == codigo_municipio) {
        struct transmicao_estado *transmicao = localizar_transmicao_estado(dados, id_transmicao);
        memcpy(resposta, requisicao->corpo, 4u);
        // a consulta devolve a situação registrada no histórico
        resposta[4] = transmicao == NULL ? TRANSMICAO_REJEITADA : transmicao->situacao;
        escrever_u16(resposta + 5, transmicao == NULL ? ENOENT : transmicao->motivo_rejeicao);
        return 0;
    }
    if (requisicao->tipo == MSG_PEDIDO_MUNICIPAL && requisicao->tamanho == 15u && requisicao->corpo[12] < QUANTIDADE_SERVICOS && ler_u16(requisicao->corpo + 13) == codigo_municipio && (id_transmicao & MASCARA_SEQUENCIA_TRANSMICAO) != 0u) {
        struct transmicao_estado *existente = localizar_transmicao_estado(dados, id_transmicao);
        if (existente == NULL) {
            struct transmicao_estado *novo;
            size_t indice = indice_transmicao_estado(dados, id_transmicao);
            if (dados->quantidade_historico == SIZE_MAX / sizeof(*novo)) {
                errno = EOVERFLOW;
                return -1;
            }
            novo = realloc(dados->historico, (dados->quantidade_historico + 1u) * sizeof(*novo));
            if (novo == NULL)
                return -1;
            dados->historico = novo;
            // abre espaço sem alterar a ordem dos ids
            memmove(&dados->historico[indice + 1u], &dados->historico[indice], (dados->quantidade_historico - indice) * sizeof(*novo));
            ++dados->quantidade_historico;
            existente = &dados->historico[indice];
            existente->id_transmicao = id_transmicao;
            existente->municipio_prestador = codigo_municipio;
            existente->id_usuario = ler_u64(requisicao->corpo + 4);
            existente->servico = requisicao->corpo[12];
            existente->situacao = TRANSMICAO_PENDENTE;
            existente->motivo_rejeicao = 0u;
            // grava o pedido pendente na fila antes de confirmar recebimento
            if (enfileirar_transmicao(dados, id_transmicao) < 0 || salvar_dados_completos(dados) < 0) {
                (void)restaurar_dados_completos(dados); // recupera o estado gravado
                return -1;
            }
        } else if (existente->municipio_prestador != codigo_municipio || existente->id_usuario != ler_u64(requisicao->corpo + 4) || existente->servico != requisicao->corpo[12]) {
            errno = EPROTO; // o reenvio deve repetir os dados do pedido
            return -1;
        }
        escrever_u32(resposta, id_transmicao);
        resposta[4] = existente->situacao; // reenvios reutilizam a situação já gravada
        escrever_u16(resposta + 5, existente->motivo_rejeicao);
        return 0;
    }
    errno = EPROTO;
    return -1;
}

static int atender_rpc_estado(uint32_t procedimento, const uint8_t *pedido, uint32_t tamanho_pedido, uint8_t *resposta, uint32_t *tamanho_resposta) {
    unsigned int indice;
    uint16_t municipio;
    struct quadro requisicao = {(uint8_t)procedimento, tamanho_pedido, (uint8_t *)pedido};

    if (procedimento == MSG_PEDIDO_MUNICIPAL && tamanho_pedido == 15u)
        municipio = ler_u16(pedido + 13);
    else if (procedimento == MSG_CONSULTA_TRANSMICAO && tamanho_pedido == 6u)
        municipio = ler_u16(pedido + 4);
    else
        return -1;
    if (indice_municipio_local(municipio, contexto_rpc.codigo_estado, &indice) < 0)
        return -1;
    *tamanho_resposta = 7u;
    return atender_municipio(contexto_rpc.dados, municipio, &requisicao, resposta);
}

static int calcular_saldo_municipal(const struct corte_mensal *corte, unsigned int indice, unsigned int servico, int64_t *estoque, uint64_t *obrigacao) {
    int64_t interno = corte->compensacoes.saldo_interno[indice][servico];
    // 50 + crédito interestadual - débito interestadual - obrigação anterior
    int64_t ajuste = (int64_t)COTA_INICIAL_MUNICIPIO + corte->compensacoes.credito_externo[indice][servico] - corte->debitos_municipais[indice][servico] - corte->compensacoes.obrigacoes[indice][servico];
    if ((ajuste > 0 && interno > INT64_MAX - ajuste) || (ajuste < 0 && interno < INT64_MIN - ajuste)) {
        errno = ERANGE;
        return -1;
    }
    int64_t saldo = interno + ajuste; // inclui o saldo intraestadual
    *estoque = saldo > 0 ? saldo : 0;
    *obrigacao = saldo < 0 ? (uint64_t)(-(saldo + 1)) + 1u : 0u; // saldo negativo vira obrigação
    return 0;
}

static int subtrair_saldo(int64_t atual, int64_t anterior, int64_t *resultado) {
    if ((anterior > 0 && atual < INT64_MIN + anterior) || (anterior < 0 && atual > INT64_MAX + anterior)) {
        errno = ERANGE;
        return -1;
    }
    *resultado = atual - anterior;
    return 0;
}

static int carregar_ciclo(struct corte_mensal *corte, const char *diretorio_dados, uint8_t codigo_estado) {
    char caminho[PATH_MAX];
    int resultado;

    if (snprintf(caminho, sizeof(caminho), "%s/estado_%u/ciclo_compensacao.bin", diretorio_dados, (unsigned int)codigo_estado) >= (int)sizeof(caminho)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    resultado = carregar_arquivo_exato(caminho, corte, sizeof(*corte));
    if (resultado < 0)
        return -1;
    if (resultado == 0) {
        memset(corte, 0, sizeof(*corte));
        corte->versao = 2u;
    }
    if (corte->versao != 2u || corte->etapa > CICLO_CONCLUIDO) {
        errno = EINVAL;
        return -1;
    }
    memcpy(corte->caminho, caminho, strlen(caminho) + 1u);
    return resultado == 0 ? salvar_arquivo(corte->caminho, corte, sizeof(*corte)) : 0;
}

static int criar_relatorio_estado(const struct dados_estado *dados, const struct corte_mensal *corte, uint8_t codigo_estado, uint8_t **relatorio, uint32_t *tamanho_relatorio) {
    size_t cabecalho = 9u + TAMANHO_VETOR_DIVIDAS * 4u + QUANTIDADE_SERVICOS * 8u + 4u;
    size_t quantidade = dados->quantidade_dividas_municipais;
    uint8_t *corpo;

    if (quantidade > (TAMANHO_MAXIMO_CORPO - cabecalho) / 19u) {
        errno = EMSGSIZE;
        return -1;
    }
    *tamanho_relatorio = (uint32_t)(cabecalho + quantidade * 19u);
    corpo = malloc(*tamanho_relatorio);
    if (corpo == NULL)
        return -1;
    escrever_u64(corpo, corte->id_ciclo);
    corpo[8] = codigo_estado;
    for (size_t i = 0; i < TAMANHO_VETOR_DIVIDAS; ++i) // codifica as dívidas do corte
        escrever_u32(corpo + 9u + i * 4u, (uint32_t)corte->dividas[i]);
    for (unsigned int servico = 0; servico < QUANTIDADE_SERVICOS; ++servico) {
        uint64_t obrigacoes = 0u; // informa à federação as obrigações pendentes por serviço
        for (size_t i = 0; i < MUNICIPIOS_POR_ESTADO; ++i)
            obrigacoes += (uint64_t)corte->compensacoes.obrigacoes[i][servico];
        escrever_u64(corpo + 9u + TAMANHO_VETOR_DIVIDAS * 4u + servico * 8u, obrigacoes);
    }
    escrever_u32(corpo + cabecalho - 4u, (uint32_t)quantidade);
    for (size_t i = 0; i < quantidade; ++i) {
        const struct divida_municipal *divida = &dados->dividas_municipais[i];
        size_t posicao = cabecalho + i * 19u;
        corpo[posicao] = divida->estado_origem;
        escrever_u16(corpo + posicao + 1u, divida->municipio_id_global);
        escrever_u64(corpo + posicao + 3u, divida->quantidade[CONSULTA]);
        escrever_u64(corpo + posicao + 11u, divida->quantidade[VACINA]);
    }
    *relatorio = corpo;
    return 0;
}

static int distribuir_cotas(struct dados_estado *dados, struct corte_mensal *corte, uint8_t codigo_estado) {
    unsigned int indice;
    unsigned int servico;
    int64_t total_estoques[QUANTIDADE_SERVICOS] = {0}; // confere a distribuição antes dos envios
    int64_t total_obrigacoes[QUANTIDADE_SERVICOS] = {0};

    if (corte->etapa != CICLO_COMPENSACAO_RECEBIDA) {
        errno = EPROTO;
        return -1;
    }

    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice) {
        for (servico = 0; servico < QUANTIDADE_SERVICOS; ++servico) {
            int64_t estoque;
            uint64_t obrigacao;
            if (calcular_saldo_municipal(corte, indice, servico, &estoque, &obrigacao) < 0 || obrigacao > INT32_MAX || total_estoques[servico] > INT64_MAX - estoque || total_obrigacoes[servico] > INT64_MAX - (int64_t)obrigacao) {
                errno = ERANGE;
                return -1;
            }
            total_estoques[servico] += estoque; // soma as cotas por serviço
            total_obrigacoes[servico] += (int64_t)obrigacao;
            corte->obrigacoes_novas[indice][servico] = (int32_t)obrigacao;
        }
    }
    for (servico = 0; servico < QUANTIDADE_SERVICOS; ++servico) {
        int64_t total_liquido;
        int64_t esperado;
        // estoques municipais - obrigações = estoque estadual - déficit, por serviço
        if (corte->estoque_estado[servico] > INT64_MAX || corte->deficit_estado[servico] > INT64_MAX || subtrair_saldo(total_estoques[servico], total_obrigacoes[servico], &total_liquido) < 0 || subtrair_saldo((int64_t)corte->estoque_estado[servico], (int64_t)corte->deficit_estado[servico], &esperado) < 0 || total_liquido != esperado) {
            errno = ERANGE;
            return -1;
        }
    }
    if (salvar_arquivo(corte->caminho, corte, sizeof(*corte)) < 0)
        return -1;

    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice) {
        uint16_t codigo_municipio = (uint16_t)(codigo_estado * MUNICIPIOS_POR_ESTADO + indice);
        uint16_t mascara = (uint16_t)(1u << indice); // seleciona apenas este município
        uint8_t corpo[42];
        int64_t consultas;
        int64_t vacinas;
        uint64_t obrigacao_consulta;
        uint64_t obrigacao_vacina;
        if ((corte->municipios_com_confirmacao & mascara) != 0u) // pula reposições confirmadas
            continue;
        if (calcular_saldo_municipal(corte, indice, CONSULTA, &consultas, &obrigacao_consulta) < 0 || calcular_saldo_municipal(corte, indice, VACINA, &vacinas, &obrigacao_vacina) < 0)
            return -1;
        escrever_u16(corpo, codigo_municipio);
        escrever_u64(corpo + 2, (uint64_t)consultas);
        escrever_u64(corpo + 10, (uint64_t)vacinas);
        escrever_u64(corpo + 18, obrigacao_consulta);
        escrever_u64(corpo + 26, obrigacao_vacina);
        escrever_u64(corpo + 34, corte->id_ciclo);
        corte->municipios_com_estoque_enviado |= mascara; // registra a tentativa antes da chamada
        if (salvar_arquivo(corte->caminho, corte, sizeof(*corte)) < 0)
            return -1;
        uint8_t confirmacao[11];
        int resultado = rpc_chamar(RPC_PROGRAMA_MUNICIPIO(codigo_municipio), MSG_REPOSICAO_MUNICIPAL, corpo, sizeof(corpo), confirmacao, sizeof(confirmacao), 1u);
        struct pollfd pendente = {rpc_descritor(), POLLIN, 0};
        // atende pedidos municipais pendentes entre reposições
        while (poll(&pendente, 1u, 0) > 0 && (pendente.revents & POLLIN) != 0)
            rpc_atender();
        if (resultado < 0)
            continue;
        if (ler_u16(confirmacao) != codigo_municipio || confirmacao[2] != 1u || ler_u64(confirmacao + 3) != corte->id_ciclo) {
            errno = EPROTO;
            return -1;
        }
        corte->municipios_com_confirmacao |= mascara; // liga o bit confirmado para retomada
        if (salvar_arquivo(corte->caminho, corte, sizeof(*corte)) < 0)
            return -1;
    }
    return finalizar_ciclo_estado(dados, corte, codigo_estado);
}

static int atender_federacao(struct dados_estado *dados, struct corte_mensal *corte, uint8_t codigo_estado, int descritor_federacao, const struct quadro *requisicao) {
    if (requisicao->tipo == MSG_SOLICITACAO_RELATORIO && requisicao->tamanho == 8u) {
        uint8_t *relatorio = NULL;
        uint32_t tamanho = 0u;
        uint64_t id_ciclo = ler_u64(requisicao->corpo);
        if (corte->etapa == CICLO_INATIVO || (corte->etapa == CICLO_CONCLUIDO && corte->id_ciclo != id_ciclo)) {
            struct corte_mensal novo = *corte; // prepara a cópia do novo ciclo
            novo.id_ciclo = id_ciclo;
            novo.etapa = CICLO_RELATORIO_ENVIADO;
            memcpy(novo.dividas, dados->dividas, sizeof(novo.dividas)); // fixa as dívidas do ciclo
            novo.compensacoes = dados->compensacoes;
            novo.municipios_com_estoque_enviado = 0u;
            novo.municipios_com_confirmacao = 0u;
            memset(novo.debitos_municipais, 0, sizeof(novo.debitos_municipais));
            memset(novo.obrigacoes_novas, 0, sizeof(novo.obrigacoes_novas));
            if (salvar_arquivo(novo.caminho, &novo, sizeof(novo)) < 0)
                return -1;
            *corte = novo;
        } else if (corte->id_ciclo != id_ciclo) {
            errno = EBUSY;
            return -1;
        }
        // envia relatório mesmo com vetor zerado e pilha vazia
        if (criar_relatorio_estado(dados, corte, codigo_estado, &relatorio, &tamanho) < 0)
            return -1;
        int resultado = enviar_quadro(descritor_federacao, MSG_RELATORIO_ESTADUAL, relatorio, tamanho);
        free(relatorio);
        return resultado;
    }
    if (requisicao->tipo == MSG_COMPENSACAO_FEDERACAO && requisicao->tamanho >= 45u) {
        uint64_t id_ciclo = ler_u64(requisicao->corpo);
        uint8_t estado_destino = requisicao->corpo[8];
        uint32_t quantidade = ler_u32(requisicao->corpo + 41u);
        size_t tamanho_esperado = 45u + (size_t)quantidade * 18u;
        uint8_t confirmacao[9] = {0u};
        unsigned int indice;
        if (id_ciclo != corte->id_ciclo || estado_destino != codigo_estado || tamanho_esperado != requisicao->tamanho) {
            errno = EPROTO;
            return -1;
        }
        if (corte->etapa == CICLO_CONCLUIDO) {
            escrever_u64(confirmacao, id_ciclo); // confirma novamente o ciclo concluído
            confirmacao[8] = 1u;
            return enviar_quadro(descritor_federacao, MSG_CONFIRMACAO_COMPENSACAO, confirmacao, sizeof(confirmacao));
        }
        if (corte->etapa == CICLO_INATIVO) {
            errno = EPROTO;
            return -1;
        }
        struct corte_mensal novo = *corte;
        uint16_t recebidos = 0u;
        memset(novo.debitos_municipais, 0, sizeof(novo.debitos_municipais));
        novo.estoque_estado[CONSULTA] = ler_u64(requisicao->corpo + 9u); // lê os saldos estaduais
        novo.estoque_estado[VACINA] = ler_u64(requisicao->corpo + 17u);
        novo.deficit_estado[CONSULTA] = ler_u64(requisicao->corpo + 25u);
        novo.deficit_estado[VACINA] = ler_u64(requisicao->corpo + 33u);
        for (indice = 0; indice < quantidade; ++indice) {
            size_t posicao = 45u + (size_t)indice * 18u;
            uint16_t municipio_id_global = ler_u16(requisicao->corpo + posicao);
            unsigned int local;
            if (indice_municipio_local(municipio_id_global, codigo_estado, &local) < 0) {
                errno = EINVAL;
                return -1;
            }
            uint64_t consultas = ler_u64(requisicao->corpo + posicao + 2u);
            uint64_t vacinas = ler_u64(requisicao->corpo + posicao + 10u);
            if ((recebidos & (1u << local)) != 0u || consultas > INT32_MAX || vacinas > INT32_MAX) {
                errno = EINVAL;
                return -1;
            }
            recebidos |= (uint16_t)(1u << local); // marca o município para detectar duplicatas
            novo.debitos_municipais[local][CONSULTA] = (int32_t)consultas;
            novo.debitos_municipais[local][VACINA] = (int32_t)vacinas;
        }
        novo.etapa = CICLO_COMPENSACAO_RECEBIDA;
        if (salvar_arquivo(novo.caminho, &novo, sizeof(novo)) < 0) // grava antes de confirmar à federação
            return -1;
        if (corte->etapa == CICLO_RELATORIO_ENVIADO)
            printf("[Estado %u] estoque do ciclo %" PRIu64 ": %" PRIu64 " consultas, %" PRIu64 " vacinas.\n", codigo_estado, id_ciclo, novo.estoque_estado[CONSULTA], novo.estoque_estado[VACINA]);
        *corte = novo;
        escrever_u64(confirmacao, id_ciclo);
        confirmacao[8] = 1u;
        // confirma recebimento antes de distribuir as cotas
        if (enviar_quadro(descritor_federacao, MSG_CONFIRMACAO_COMPENSACAO, confirmacao, sizeof(confirmacao)) < 0)
            return -1;
        if (distribuir_cotas(dados, corte, codigo_estado) < 0) {
            perror("Não foi possível distribuir os estoques municipais");
        }
        return 0;
    }
    errno = EPROTO;
    return -1;
}

static void encerrar_municipios(struct municipio_local municipios[MUNICIPIOS_POR_ESTADO]) {
    unsigned int indice;
    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice)
        if (municipios[indice].pid > 0)
            (void)kill(municipios[indice].pid, SIGTERM); // pede o encerramento do filho
    for (indice = 0; indice < MUNICIPIOS_POR_ESTADO; ++indice)
        if (municipios[indice].pid > 0)
            (void)waitpid(municipios[indice].pid, NULL, 0); // recolhe o processo após a saída
}
