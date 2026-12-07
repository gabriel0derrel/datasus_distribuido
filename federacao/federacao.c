#include "model.h"
#include "network.h"
#include "protocol.h"

#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define PORTA_FEDERACAO_PADRAO 1701u
#define INTERVALO_MENSAL_SEGUNDOS (30u * 24u * 60u * 60u)
#define TAMANHO_ENDERECO 256u
#define TEMPO_ESPERA_REDE 60

struct estado_conectado {
    char endereco[TAMANHO_ENDERECO];
    uint16_t porta;
    int cadastrado;
    int descritor;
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
            "Uso: %s [--bind ENDERECO] [--port PORTA] "
            "[--interval-seconds SEGUNDOS]\n"
            "Use --interval-seconds 0 para fazer repasses apenas ao digitar "
            "\"settle\".\n", programa);
}

static int conectar_estado(struct estado_conectado *estado,
                           uint8_t codigo_estado)
{
    uint8_t corpo_identificacao = codigo_estado;
    struct frame resposta;
    int descritor;
    int recebido;
    struct timeval limite;

    if (estado->descritor >= 0)
        return 0;
    descritor = tcp_connect(estado->endereco, estado->porta);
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
    recebido = recv_frame(descritor, &resposta);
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

static int cadastrar_estado(int servidor,
                            struct estado_conectado estados[MAX_STATES])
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
    recebido = recv_frame(descritor, &requisicao);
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
    if (codigo_cadastrado >= 0)
        (void)conectar_estado(&estados[codigo_cadastrado],
                              (uint8_t)codigo_cadastrado);
    return 0;
}

static void desconectar_estado(struct estado_conectado *estado)
{
    if (estado->descritor >= 0)
        close(estado->descritor);
    estado->descritor = -1;
}

static void calcular_cotas(
    const uint8_t tabelas[MAX_STATES][DEBT_TABLE_SIZE],
    const int disponivel[MAX_STATES], uint8_t codigo_estado,
    uint32_t cotas[SERVICE_COUNT])
{
    unsigned int servico;

    for (servico = 0; servico < SERVICE_COUNT; ++servico) {
        int64_t saldo = INITIAL_STATE_QUOTA;
        unsigned int outro_estado;
        for (outro_estado = 0; outro_estado < MAX_STATES; ++outro_estado) {
            if (outro_estado == codigo_estado)
                continue;
            saldo += tabelas[codigo_estado]
                              [debt_index((uint8_t)outro_estado,
                                             (enum servico)servico)];
            if (disponivel[outro_estado]) {
                saldo -= tabelas[outro_estado]
                                  [debt_index(codigo_estado,
                                                 (enum servico)servico)];
            }
        }
        cotas[servico] = saldo > 0 ? (uint32_t)saldo : 0u;
    }
}

static int realizar_repasse(
    struct estado_conectado estados[MAX_STATES])
{
    uint8_t tabelas[MAX_STATES][DEBT_TABLE_SIZE] = {{0}};
    int disponivel[MAX_STATES] = {0};
    unsigned int codigo_estado;
    unsigned int recebidas = 0;
    unsigned int concluidas = 0;

    for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
        struct estado_conectado *estado = &estados[codigo_estado];
        struct frame resposta;
        int recebido;
        if (!estado->cadastrado)
            continue;
        if (estado->descritor < 0 &&
            conectar_estado(estado, (uint8_t)codigo_estado) < 0) {
            fprintf(stderr, "Estado %u indisponível em %s:%u.\n",
                    codigo_estado, estado->endereco, estado->porta);
            continue;
        }
        if (send_frame(estado->descritor, MSG_FED_TABLE_REQUEST,
                          NULL, 0u) < 0) {
            desconectar_estado(estado);
            continue;
        }
        recebido = recv_frame(estado->descritor, &resposta);
        if (recebido != 1 ||
            resposta.type != MSG_STATE_DEBT_TABLE ||
            resposta.length != DEBT_TABLE_SIZE) {
            if (recebido == 1)
                free_frame(&resposta);
            desconectar_estado(estado);
            fprintf(stderr, "Não foi possível obter as dívidas do Estado %u.\n",
                    codigo_estado);
            continue;
        }
        memcpy(tabelas[codigo_estado], resposta.body,
               DEBT_TABLE_SIZE);
        free_frame(&resposta);
        disponivel[codigo_estado] = 1;
        ++recebidas;
    }

    for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
        if (estados[codigo_estado].cadastrado &&
            !disponivel[codigo_estado]) {
            fprintf(stderr, "Repasse adiado: nem todos os Estados cadastrados "
                    "responderam à consulta de dívidas.\n");
            return -1;
        }
    }

    for (codigo_estado = 0; codigo_estado < MAX_STATES; ++codigo_estado) {
        uint32_t cotas[SERVICE_COUNT];
        uint8_t corpo[8];
        struct frame resposta;
        int recebido;
        struct estado_conectado *estado = &estados[codigo_estado];

        if (!disponivel[codigo_estado])
            continue;
        calcular_cotas(tabelas, disponivel, (uint8_t)codigo_estado, cotas);
        write_u32(corpo, cotas[CONSULTA]);
        write_u32(corpo + 4, cotas[VACINA]);
        if (send_frame(estado->descritor, MSG_FED_ALLOCATION,
                          corpo, sizeof(corpo)) < 0) {
            desconectar_estado(estado);
            continue;
        }
        recebido = recv_frame(estado->descritor, &resposta);
        if (recebido != 1 || resposta.type != MSG_STATE_ALLOCATION_ACK ||
            resposta.length != 1u || resposta.body[0] != 1u) {
            if (recebido == 1)
                free_frame(&resposta);
            desconectar_estado(estado);
            fprintf(stderr, "Estado %u não confirmou o repasse.\n",
                    codigo_estado);
            continue;
        }
        free_frame(&resposta);
        printf("Repasse concluído para o Estado %u: %" PRIu32
               " consultas e %" PRIu32 " vacinas.\n",
               codigo_estado, cotas[CONSULTA], cotas[VACINA]);
        ++concluidas;
    }
    fflush(stdout);
    fprintf(stderr, "Repasse: %u Estado(s) responderam; %u confirmaram.\n",
            recebidas, concluidas);
    return concluidas > 0u ? 0 : -1;
}

static void processar_comando(char *linha,
                              struct estado_conectado estados[MAX_STATES])
{
    char *cursor = linha;
    while (*cursor == ' ' || *cursor == '\t')
        ++cursor;
    if (strncmp(cursor, "settle", 6u) == 0 &&
        (cursor[6] == '\0' || cursor[6] == '\n' || cursor[6] == '\r' ||
         cursor[6] == ' ' || cursor[6] == '\t')) {
        (void)realizar_repasse(estados);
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
        } else {
            uso(argumentos[0]);
            return 2;
        }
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
        resultado = poll(descritores, quantidade, espera);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (intervalo > 0ul && time(NULL) >= proximo_repasse) {
            (void)realizar_repasse(estados);
            proximo_repasse = time(NULL) + (time_t)intervalo;
        }
        if (resultado > 0) {
            nfds_t indice;
            for (indice = 0; indice < quantidade; ++indice) {
                if (descritores[indice].revents == 0)
                    continue;
                if (estados_descritores[indice] == -1 &&
                    (descritores[indice].revents & POLLIN) != 0) {
                    (void)cadastrar_estado(servidor, estados);
                    break;
                } else if (estados_descritores[indice] == -2) {
                    char linha[128];
                    if (fgets(linha, sizeof(linha), stdin) == NULL) {
                        stdin_ativo = 0;
                    } else {
                        processar_comando(linha, estados);
                    }
                } else if (estados_descritores[indice] >= 0) {
                    unsigned int codigo_estado =
                        (unsigned int)estados_descritores[indice];
                    if ((descritores[indice].revents &
                         (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                        desconectar_estado(&estados[codigo_estado]);
                    } else if ((descritores[indice].revents & POLLIN) != 0) {
                        fprintf(stderr, "Mensagem inesperada do Estado %u.\n",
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
