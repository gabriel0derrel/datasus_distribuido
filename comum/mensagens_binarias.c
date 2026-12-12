#include "mensagens_binarias.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <limits.h>

#define ASSINATURA_QUADRO UINT32_C(0x44535553)
#define TAMANHO_CABECALHO_QUADRO 10u
#define TAMANHO_CRC 4u

/* Calcula CRC32 para verificar a integridade de cada quadro enviado. */
uint32_t calcular_crc32(const uint8_t *dados, uint32_t tamanho) {
    uint32_t crc = UINT32_C(0xffffffff);
    uint32_t indice;

    for (indice = 0; indice < tamanho; ++indice) {
        unsigned int bit;
        crc ^= dados[indice];
        for (bit = 0; bit < 8u; ++bit) {
            uint32_t mascara = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1u) ^ (UINT32_C(0xedb88320) & mascara);
        }
    }
    return crc ^ UINT32_C(0xffffffff);
}

/* Repete a escrita até enviar todos os bytes do quadro ou ocorrer um erro. */
static int escrever_tudo(int descritor, const uint8_t *dados, size_t tamanho) {
    size_t total = 0;

    while (total < tamanho) {
        ssize_t escritos = write(descritor, dados + total, tamanho - total);
        if (escritos < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (escritos == 0) {
            errno = EPIPE;
            return -1;
        }
        total += (size_t)escritos;
    }
    return 0;
}

/* 1: leitura completa, 0: EOF antes de qualquer byte, -1: falha/truncamento. */
/* Repete a leitura até completar o tamanho esperado dentro do timeout. */
static int ler_tudo(int descritor, uint8_t *dados, size_t tamanho, int64_t limite_ms) {
    size_t total = 0;

    while (total < tamanho) {
        struct timespec agora;
        struct pollfd evento = {descritor, POLLIN, 0};
        int espera = -1;
        int pronto;
        ssize_t lidos;
        if (limite_ms != 0) {
            if (clock_gettime(CLOCK_MONOTONIC, &agora) < 0)
                return -1;
            int64_t restante = limite_ms - ((int64_t)agora.tv_sec * 1000 + agora.tv_nsec / 1000000);
            if (restante <= 0) {
                errno = ETIMEDOUT;
                return -1;
            }
            espera = restante > INT_MAX ? INT_MAX : (int)restante;
        }
        pronto = poll(&evento, 1u, espera);
        if (pronto < 0 && errno == EINTR)
            continue;
        if (pronto <= 0) {
            if (pronto == 0)
                errno = ETIMEDOUT;
            return -1;
        }
        lidos = recv(descritor, dados + total, tamanho - total, MSG_DONTWAIT);
        if (lidos < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return -1;
        }
        if (lidos == 0) {
            if (total == 0)
                return 0;
            errno = EPROTO;
            return -1;
        }
        total += (size_t)lidos;
    }
    return 1;
}

/* Decodifica um inteiro de 16 bits em ordem de rede. */
uint16_t ler_u16(const uint8_t *dados) {
    return (uint16_t)(((uint16_t)dados[0] << 8u) | (uint16_t)dados[1]);
}

/* Decodifica um inteiro de 32 bits em ordem de rede. */
uint32_t ler_u32(const uint8_t *dados) {
    return ((uint32_t)dados[0] << 24u) | ((uint32_t)dados[1] << 16u) | ((uint32_t)dados[2] << 8u) | (uint32_t)dados[3];
}

/* Decodifica um inteiro de 64 bits em ordem de rede. */
uint64_t ler_u64(const uint8_t *dados) {
    return ((uint64_t)ler_u32(dados) << 32u) | (uint64_t)ler_u32(dados + 4);
}

/* Codifica um inteiro de 16 bits em ordem de rede. */
void escrever_u16(uint8_t *dados, uint16_t valor) {
    dados[0] = (uint8_t)(valor >> 8u);
    dados[1] = (uint8_t)valor;
}

/* Codifica um inteiro de 32 bits em ordem de rede. */
void escrever_u32(uint8_t *dados, uint32_t valor) {
    dados[0] = (uint8_t)(valor >> 24u);
    dados[1] = (uint8_t)(valor >> 16u);
    dados[2] = (uint8_t)(valor >> 8u);
    dados[3] = (uint8_t)valor;
}

/* Codifica um inteiro de 64 bits em ordem de rede. */
void escrever_u64(uint8_t *dados, uint64_t valor) {
    escrever_u32(dados, (uint32_t)(valor >> 32u));
    escrever_u32(dados + 4, (uint32_t)valor);
}

/* Monta o cabeçalho, anexa o CRC32 e envia um quadro binário TCP. */
int enviar_quadro(int descritor, uint8_t tipo, const void *corpo, uint32_t tamanho) {
    uint8_t *quadro;
    uint32_t tamanho_conteudo;
    size_t tamanho_total;
    int resultado;

    if (tamanho > TAMANHO_MAXIMO_CORPO || (tamanho > 0u && corpo == NULL)) {
        errno = EINVAL;
        return -1;
    }

    tamanho_conteudo = tamanho + TAMANHO_CRC;
    tamanho_total = TAMANHO_CABECALHO_QUADRO + (size_t)tamanho_conteudo;
    quadro = malloc(tamanho_total);
    if (quadro == NULL)
        return -1;

    escrever_u32(quadro, ASSINATURA_QUADRO);
    quadro[4] = 1u; /* Versão no cabeçalho do quadro TCP. */
    quadro[5] = tipo;
    escrever_u32(quadro + 6, tamanho_conteudo);
    escrever_u32(quadro + TAMANHO_CABECALHO_QUADRO, calcular_crc32((const uint8_t *)corpo, tamanho));
    if (tamanho > 0u)
        memcpy(quadro + TAMANHO_CABECALHO_QUADRO + TAMANHO_CRC, corpo, tamanho);

    resultado = escrever_tudo(descritor, quadro, tamanho_total);
    free(quadro);
    return resultado;
}

/* Lê um quadro, valida tamanho, assinatura e CRC32 e devolve o corpo. */
int receber_quadro(int descritor, struct quadro *quadro_recebido) {
    uint8_t cabecalho[TAMANHO_CABECALHO_QUADRO];
    uint8_t *conteudo;
    uint32_t tamanho_conteudo;
    uint32_t tamanho_corpo;
    uint32_t crc_recebido;
    int resultado;
    int64_t limite_ms = 0;
    struct timeval prazo_recebimento;
    socklen_t tamanho_prazo = sizeof(prazo_recebimento);
    struct timespec agora;

    if (getsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &prazo_recebimento, &tamanho_prazo) < 0)
        return -1;
    if (prazo_recebimento.tv_sec != 0 || prazo_recebimento.tv_usec != 0) {
        if (clock_gettime(CLOCK_MONOTONIC, &agora) < 0)
            return -1;
        limite_ms = ((int64_t)agora.tv_sec + prazo_recebimento.tv_sec) * 1000 + agora.tv_nsec / 1000000 + (prazo_recebimento.tv_usec + 999) / 1000;
    }

    if (quadro_recebido == NULL) {
        errno = EINVAL;
        return -1;
    }
    memset(quadro_recebido, 0, sizeof(*quadro_recebido));

    resultado = ler_tudo(descritor, cabecalho, sizeof(cabecalho), limite_ms);
    if (resultado <= 0)
        return resultado;
    if (ler_u32(cabecalho) != ASSINATURA_QUADRO || cabecalho[4] != 1u) {
        errno = EPROTO;
        return -1;
    }

    tamanho_conteudo = ler_u32(cabecalho + 6);
    if (tamanho_conteudo < TAMANHO_CRC || tamanho_conteudo > TAMANHO_MAXIMO_CORPO + TAMANHO_CRC) {
        errno = EMSGSIZE;
        return -1;
    }

    conteudo = malloc(tamanho_conteudo);
    if (conteudo == NULL)
        return -1;
    resultado = ler_tudo(descritor, conteudo, tamanho_conteudo, limite_ms);
    if (resultado != 1) {
        free(conteudo);
        return resultado == 0 ? -1 : resultado;
    }

    tamanho_corpo = tamanho_conteudo - TAMANHO_CRC;
    crc_recebido = ler_u32(conteudo);
    if (crc_recebido != calcular_crc32(conteudo + TAMANHO_CRC, tamanho_corpo)) {
        free(conteudo);
        errno = EBADMSG;
        return -1;
    }

    quadro_recebido->tipo = cabecalho[5];
    quadro_recebido->tamanho = tamanho_corpo;
    if (tamanho_corpo > 0u) {
        quadro_recebido->corpo = malloc(tamanho_corpo);
        if (quadro_recebido->corpo == NULL) {
            free(conteudo);
            return -1;
        }
        memcpy(quadro_recebido->corpo, conteudo + TAMANHO_CRC, tamanho_corpo);
    }
    free(conteudo);
    return 1;
}

/* Libera a memória do corpo recebido e limpa o descritor de quadro. */
void liberar_quadro(struct quadro *quadro_recebido) {
    if (quadro_recebido == NULL)
        return;
    free(quadro_recebido->corpo);
    memset(quadro_recebido, 0, sizeof(*quadro_recebido));
}
