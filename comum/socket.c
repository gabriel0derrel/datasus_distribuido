#include "socket.h"

#include <errno.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

#define TEMPO_CONEXAO_MS 1000

/* Tenta conectar um socket TCP respeitando o tempo limite configurado. */
static int conectar_com_prazo(int descritor, const struct sockaddr *endereco, socklen_t tamanho_endereco) {
    struct pollfd evento;
    socklen_t tamanho_erro = sizeof(int);
    int opcoes = fcntl(descritor, F_GETFL, 0);
    int erro_conexao;
    int resultado;
    int conectado = 0;

    if (opcoes < 0 || fcntl(descritor, F_SETFL, opcoes | O_NONBLOCK) < 0)
        return -1;
    if (connect(descritor, endereco, tamanho_endereco) == 0) {
        conectado = 1;
    } else if (errno == EINPROGRESS || errno == EINTR) {
        evento.fd = descritor;
        evento.events = POLLOUT;
        evento.revents = 0;
        do {
            resultado = poll(&evento, 1u, TEMPO_CONEXAO_MS);
        } while (resultado < 0 && errno == EINTR);
        if (resultado == 0) {
            errno = ETIMEDOUT;
        } else if (resultado > 0 && getsockopt(descritor, SOL_SOCKET, SO_ERROR, &erro_conexao, &tamanho_erro) == 0) {
            if (erro_conexao == 0)
                conectado = 1;
            else
                errno = erro_conexao;
        }
    }
    erro_conexao = errno;
    if (fcntl(descritor, F_SETFL, opcoes) < 0 && conectado)
        return -1;
    if (!conectado) {
        errno = erro_conexao;
        return -1;
    }
    return 0;
}

/* Vincula o socket TCP a um endereço local quando o processo fornece uma porta. */
static int vincular_origem(int descritor, int familia, const char *endereco, uint16_t porta) {
    struct addrinfo criterios = {0}, *enderecos, *atual;
    char servico[6];
    int reutilizar = 1, resultado = -1;

    criterios.ai_family = familia;
    criterios.ai_socktype = SOCK_STREAM;
    criterios.ai_flags = AI_PASSIVE;
    snprintf(servico, sizeof(servico), "%u", (unsigned int)porta);
    if (strcmp(endereco, "0.0.0.0") == 0)
        endereco = NULL;
    if (getaddrinfo(endereco, servico, &criterios, &enderecos) != 0) {
        errno = EINVAL;
        return -1;
    }
    (void)setsockopt(descritor, SOL_SOCKET, SO_REUSEADDR, &reutilizar, sizeof(reutilizar));
    for (atual = enderecos; atual != NULL; atual = atual->ai_next) {
        if (bind(descritor, atual->ai_addr, atual->ai_addrlen) == 0) {
            resultado = 0;
            break;
        }
    }
    freeaddrinfo(enderecos);
    return resultado;
}

/* Cria um socket TCP configurado para servidor ou cliente. */
static int abrir_socket(const char *endereco, uint16_t porta, int servidor, int fila_espera, const char *origem, uint16_t porta_origem) {
    struct addrinfo criterios;
    struct addrinfo *enderecos = NULL;
    struct addrinfo *atual;
    char servico[6];
    int descritor = -1;
    int erro;

    if (endereco == NULL || porta == 0u) {
        errno = EINVAL;
        return -1;
    }
    (void)snprintf(servico, sizeof(servico), "%u", (unsigned int)porta);
    memset(&criterios, 0, sizeof(criterios));
    criterios.ai_family = AF_UNSPEC;
    criterios.ai_socktype = SOCK_STREAM;
    criterios.ai_flags = servidor ? AI_PASSIVE : 0;

    erro = getaddrinfo(endereco, servico, &criterios, &enderecos);
    if (erro != 0) {
        errno = EINVAL;
        return -1;
    }

    for (atual = enderecos; atual != NULL; atual = atual->ai_next) {
        int reutilizar = 1;
        descritor = socket(atual->ai_family, atual->ai_socktype, atual->ai_protocol);
        if (descritor < 0)
            continue;
        if (servidor) {
            (void)setsockopt(descritor, SOL_SOCKET, SO_REUSEADDR, &reutilizar, sizeof(reutilizar));
            if (bind(descritor, atual->ai_addr, atual->ai_addrlen) == 0 && listen(descritor, fila_espera) == 0)
                break;
        } else if (vincular_origem(descritor, atual->ai_family, origem, porta_origem) == 0 && conectar_com_prazo(descritor, atual->ai_addr, atual->ai_addrlen) == 0) {
            break;
        }
        close(descritor);
        descritor = -1;
    }

    freeaddrinfo(enderecos);
    return descritor;
}

/* Abre e vincula o ponto TCP usado pela Federação ou por um Estado. */
int abrir_servidor_tcp(const char *endereco, uint16_t porta, int fila_espera) {
    return abrir_socket(endereco, porta, 1, fila_espera, NULL, 0u);
}

/* Cria uma conexão TCP cliente para enviar registros ou mensagens. */
int conectar_tcp(const char *endereco, uint16_t porta, const char *origem, uint16_t porta_origem) {
    return abrir_socket(endereco, porta, 0, 0, origem, porta_origem);
}

/* Separa HOST:PORTA em dois campos usados pelas funções de rede. */
int separar_endereco_e_porta(const char *texto, char *endereco, size_t capacidade_endereco, uint16_t *porta) {
    const char *separador;
    char *fim;
    unsigned long numero_porta;
    size_t tamanho_endereco;

    if (texto == NULL || endereco == NULL || capacidade_endereco == 0u || porta == NULL) {
        errno = EINVAL;
        return -1;
    }
    separador = strrchr(texto, ':');
    if (separador == NULL || separador == texto || separador[1] == '\0') {
        errno = EINVAL;
        return -1;
    }
    tamanho_endereco = (size_t)(separador - texto);
    if (tamanho_endereco >= capacidade_endereco) {
        errno = ENAMETOOLONG;
        return -1;
    }
    numero_porta = strtoul(separador + 1, &fim, 10);
    if (*fim != '\0' || numero_porta == 0ul || numero_porta > 65535ul) {
        errno = EINVAL;
        return -1;
    }
    memcpy(endereco, texto, tamanho_endereco);
    endereco[tamanho_endereco] = '\0';
    *porta = (uint16_t)numero_porta;
    return 0;
}
