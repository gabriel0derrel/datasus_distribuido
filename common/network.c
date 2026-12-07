#include "network.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int abrir_socket(const char *endereco, uint16_t porta, int servidor,
                        int fila_espera)
{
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
        descritor = socket(atual->ai_family, atual->ai_socktype,
                           atual->ai_protocol);
        if (descritor < 0)
            continue;
        if (servidor) {
            (void)setsockopt(descritor, SOL_SOCKET, SO_REUSEADDR, &reutilizar,
                             sizeof(reutilizar));
            if (bind(descritor, atual->ai_addr, atual->ai_addrlen) == 0 &&
                listen(descritor, fila_espera) == 0)
                break;
        } else if (connect(descritor, atual->ai_addr, atual->ai_addrlen) == 0) {
            break;
        }
        close(descritor);
        descritor = -1;
    }

    freeaddrinfo(enderecos);
    return descritor;
}

int tcp_listen(const char *endereco, uint16_t porta, int fila_espera)
{
    return abrir_socket(endereco, porta, 1, fila_espera);
}

int tcp_connect(const char *endereco, uint16_t porta)
{
    return abrir_socket(endereco, porta, 0, 0);
}

int parse_endpoint(const char *texto, char *endereco,
                     size_t tamanho_endereco, uint16_t *porta)
{
    const char *separador;
    char *fim;
    unsigned long numero_porta;
    size_t tamanho_host;

    if (texto == NULL || endereco == NULL || tamanho_endereco == 0u ||
        porta == NULL) {
        errno = EINVAL;
        return -1;
    }
    separador = strrchr(texto, ':');
    if (separador == NULL || separador == texto || separador[1] == '\0') {
        errno = EINVAL;
        return -1;
    }
    tamanho_host = (size_t)(separador - texto);
    if (tamanho_host >= tamanho_endereco) {
        errno = ENAMETOOLONG;
        return -1;
    }
    numero_porta = strtoul(separador + 1, &fim, 10);
    if (*fim != '\0' || numero_porta == 0ul || numero_porta > 65535ul) {
        errno = EINVAL;
        return -1;
    }
    memcpy(endereco, texto, tamanho_host);
    endereco[tamanho_host] = '\0';
    *porta = (uint16_t)numero_porta;
    return 0;
}
