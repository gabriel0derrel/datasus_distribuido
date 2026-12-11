#include "protocol.h"

#include <errno.h>
#include <poll.h>
#include <limits.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FRAME_MAGIC UINT32_C(0x44535553)
#define PROTOCOL_VERSION 1u
#define FRAME_HEADER_SIZE 10u
#define CRC_SIZE 4u

uint32_t protocol_crc32(const uint8_t *dados, uint32_t tamanho)
{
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

static int escrever_tudo(int descritor, const uint8_t *dados, size_t tamanho)
{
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
static int ler_tudo(int descritor, uint8_t *dados, size_t tamanho)
{
    size_t total = 0;

    while (total < tamanho) {
        ssize_t lidos = read(descritor, dados + total, tamanho - total);
        if (lidos < 0) {
            if (errno == EINTR)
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

uint16_t read_u16(const uint8_t *dados)
{
    return (uint16_t)(((uint16_t)dados[0] << 8u) | (uint16_t)dados[1]);
}

uint32_t read_u32(const uint8_t *dados)
{
    return ((uint32_t)dados[0] << 24u) | ((uint32_t)dados[1] << 16u) |
           ((uint32_t)dados[2] << 8u) | (uint32_t)dados[3];
}

uint64_t read_u64(const uint8_t *dados)
{
    return ((uint64_t)read_u32(dados) << 32u) | (uint64_t)read_u32(dados + 4);
}

void write_u16(uint8_t *dados, uint16_t valor)
{
    dados[0] = (uint8_t)(valor >> 8u);
    dados[1] = (uint8_t)valor;
}

void write_u32(uint8_t *dados, uint32_t valor)
{
    dados[0] = (uint8_t)(valor >> 24u);
    dados[1] = (uint8_t)(valor >> 16u);
    dados[2] = (uint8_t)(valor >> 8u);
    dados[3] = (uint8_t)valor;
}

void write_u64(uint8_t *dados, uint64_t valor)
{
    write_u32(dados, (uint32_t)(valor >> 32u));
    write_u32(dados + 4, (uint32_t)valor);
}

int send_frame(int descritor, uint8_t tipo, const void *corpo,
                  uint32_t tamanho)
{
    uint8_t *quadro;
    uint32_t tamanho_payload;
    size_t tamanho_total;
    int resultado;

    if (tamanho > MAX_FRAME_BODY_SIZE || (tamanho > 0u && corpo == NULL)) {
        errno = EINVAL;
        return -1;
    }

    tamanho_payload = tamanho + CRC_SIZE;
    tamanho_total = FRAME_HEADER_SIZE + (size_t)tamanho_payload;
    quadro = malloc(tamanho_total);
    if (quadro == NULL)
        return -1;

    write_u32(quadro, FRAME_MAGIC);
    quadro[4] = PROTOCOL_VERSION;
    quadro[5] = tipo;
    write_u32(quadro + 6, tamanho_payload);
    write_u32(quadro + FRAME_HEADER_SIZE,
               protocol_crc32((const uint8_t *)corpo, tamanho));
    if (tamanho > 0u)
        memcpy(quadro + FRAME_HEADER_SIZE + CRC_SIZE, corpo, tamanho);

    resultado = escrever_tudo(descritor, quadro, tamanho_total);
    free(quadro);
    return resultado;
}

int recv_frame(int descritor, struct frame *quadro_recebido)
{
    uint8_t cabecalho[FRAME_HEADER_SIZE];
    uint8_t *payload;
    uint32_t tamanho_payload;
    uint32_t tamanho_corpo;
    uint32_t crc_recebido;
    int resultado;

    if (quadro_recebido == NULL) {
        errno = EINVAL;
        return -1;
    }
    memset(quadro_recebido, 0, sizeof(*quadro_recebido));

    resultado = ler_tudo(descritor, cabecalho, sizeof(cabecalho));
    if (resultado <= 0)
        return resultado;
    if (read_u32(cabecalho) != FRAME_MAGIC ||
        cabecalho[4] != PROTOCOL_VERSION) {
        errno = EPROTO;
        return -1;
    }

    tamanho_payload = read_u32(cabecalho + 6);
    if (tamanho_payload < CRC_SIZE ||
        tamanho_payload > MAX_FRAME_BODY_SIZE + CRC_SIZE) {
        errno = EMSGSIZE;
        return -1;
    }

    payload = malloc(tamanho_payload);
    if (payload == NULL)
        return -1;
    resultado = ler_tudo(descritor, payload, tamanho_payload);
    if (resultado != 1) {
        free(payload);
        return resultado == 0 ? -1 : resultado;
    }

    tamanho_corpo = tamanho_payload - CRC_SIZE;
    crc_recebido = read_u32(payload);
    if (crc_recebido != protocol_crc32(payload + CRC_SIZE, tamanho_corpo)) {
        free(payload);
        errno = EBADMSG;
        return -1;
    }

    quadro_recebido->type = cabecalho[5];
    quadro_recebido->length = tamanho_corpo;
    if (tamanho_corpo > 0u) {
        quadro_recebido->body = malloc(tamanho_corpo);
        if (quadro_recebido->body == NULL) {
            free(payload);
            return -1;
        }
        memcpy(quadro_recebido->body, payload + CRC_SIZE, tamanho_corpo);
    }
    free(payload);
    return 1;
}

static int ler_tudo_ate_prazo(int descritor, uint8_t *dados, size_t tamanho,
                               const struct timespec *prazo, int permitir_eof)
{
    size_t total = 0u;
    while (total < tamanho) {
        struct timespec agora;
        int64_t restante_ms;
        struct pollfd pfd;
        int pronto;
        ssize_t lidos;
        if (clock_gettime(CLOCK_MONOTONIC, &agora) < 0)
            return -1;
        restante_ms = (int64_t)(prazo->tv_sec - agora.tv_sec) * 1000 +
            (prazo->tv_nsec - agora.tv_nsec) / 1000000;
        if (restante_ms <= 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        pfd.fd = descritor;
        pfd.events = POLLIN;
        pfd.revents = 0;
        do {
            pronto = poll(&pfd, 1u,
                          restante_ms > INT_MAX ? INT_MAX : (int)restante_ms);
        } while (pronto < 0 && errno == EINTR);
        if (pronto == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (pronto < 0)
            return -1;
        do {
            lidos = read(descritor, dados + total, tamanho - total);
        } while (lidos < 0 && errno == EINTR);
        if (lidos < 0)
            return -1;
        if (lidos == 0) {
            if (total == 0u && permitir_eof)
                return 0;
            errno = EPROTO;
            return -1;
        }
        total += (size_t)lidos;
    }
    return 1;
}

int recv_frame_timeout(int descritor, struct frame *quadro_recebido,
                       unsigned int timeout_ms)
{
    uint8_t cabecalho[FRAME_HEADER_SIZE];
    uint8_t *payload;
    uint32_t tamanho_payload;
    uint32_t tamanho_corpo;
    uint32_t crc_recebido;
    struct timespec prazo;
    int resultado;

    if (quadro_recebido == NULL || timeout_ms == 0u) {
        errno = EINVAL;
        return -1;
    }
    memset(quadro_recebido, 0, sizeof(*quadro_recebido));
    if (clock_gettime(CLOCK_MONOTONIC, &prazo) < 0)
        return -1;
    prazo.tv_sec += (time_t)(timeout_ms / 1000u);
    prazo.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (prazo.tv_nsec >= 1000000000L) {
        ++prazo.tv_sec;
        prazo.tv_nsec -= 1000000000L;
    }

    resultado = ler_tudo_ate_prazo(descritor, cabecalho, sizeof(cabecalho),
                                   &prazo, 1);
    if (resultado <= 0)
        return resultado;
    if (read_u32(cabecalho) != FRAME_MAGIC ||
        cabecalho[4] != PROTOCOL_VERSION) {
        errno = EPROTO;
        return -1;
    }
    tamanho_payload = read_u32(cabecalho + 6);
    if (tamanho_payload < CRC_SIZE ||
        tamanho_payload > MAX_FRAME_BODY_SIZE + CRC_SIZE) {
        errno = EMSGSIZE;
        return -1;
    }
    payload = malloc(tamanho_payload);
    if (payload == NULL)
        return -1;
    resultado = ler_tudo_ate_prazo(descritor, payload, tamanho_payload,
                                   &prazo, 0);
    if (resultado != 1) {
        free(payload);
        return -1;
    }
    tamanho_corpo = tamanho_payload - CRC_SIZE;
    crc_recebido = read_u32(payload);
    if (crc_recebido != protocol_crc32(payload + CRC_SIZE, tamanho_corpo)) {
        free(payload);
        errno = EBADMSG;
        return -1;
    }
    quadro_recebido->type = cabecalho[5];
    quadro_recebido->length = tamanho_corpo;
    if (tamanho_corpo > 0u) {
        quadro_recebido->body = malloc(tamanho_corpo);
        if (quadro_recebido->body == NULL) {
            free(payload);
            return -1;
        }
        memcpy(quadro_recebido->body, payload + CRC_SIZE, tamanho_corpo);
    }
    free(payload);
    return 1;
}

void free_frame(struct frame *quadro_recebido)
{
    if (quadro_recebido == NULL)
        return;
    free(quadro_recebido->body);
    memset(quadro_recebido, 0, sizeof(*quadro_recebido));
}
