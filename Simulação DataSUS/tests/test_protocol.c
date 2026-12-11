#include "protocol.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void testar_crc32_padrao(void)
{
    static const uint8_t texto[] = "123456789";
    assert(protocol_crc32(texto, 9u) == UINT32_C(0xcbf43926));
}

static void testar_quadro_valido(void)
{
    int canais[2];
    const uint8_t corpo[] = {0x12u, 0x34u, 0x56u};
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(send_frame(canais[0], MSG_MUNI_SERVICE,
                      corpo, sizeof(corpo)) == 0);
    assert(recv_frame(canais[1], &recebido) == 1);
    assert(recebido.type == MSG_MUNI_SERVICE);
    assert(recebido.length == sizeof(corpo));
    assert(memcmp(recebido.body, corpo, sizeof(corpo)) == 0);
    free_frame(&recebido);
    close(canais[0]);
    close(canais[1]);
}

static void testar_quadro_vazio(void)
{
    int canais[2];
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(send_frame(canais[0], MSG_FED_TABLE_REQUEST, NULL, 0u) == 0);
    assert(recv_frame(canais[1], &recebido) == 1);
    assert(recebido.type == MSG_FED_TABLE_REQUEST);
    assert(recebido.length == 0u);
    assert(recebido.body == NULL);
    free_frame(&recebido);
    close(canais[0]);
    close(canais[1]);
}

static void testar_crc_invalido(void)
{
    int canais[2];
    /* CRC32 de "abc" com corpo "abd": o recebimento deve rejeitá-lo. */
    const uint8_t quadro_corrompido[] = {
        'D', 'S', 'U', 'S', 1u, MSG_FED_REGISTER,
        0u, 0u, 0u, 7u,
        0x35u, 0x24u, 0x41u, 0xc2u, 'a', 'b', 'd'
    };
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(write(canais[0], quadro_corrompido,
                 sizeof(quadro_corrompido)) ==
           (ssize_t)sizeof(quadro_corrompido));
    errno = 0;
    assert(recv_frame(canais[1], &recebido) == -1);
    assert(errno == EBADMSG);
    close(canais[0]);
    close(canais[1]);
}

static void testar_cabecalho_invalido(void)
{
    int canais[2];
    const uint8_t cabecalho[] = {
        'B', 'A', 'D', '!', 1u, MSG_MUNI_SERVICE,
        0u, 0u, 0u, 4u
    };
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(write(canais[0], cabecalho, sizeof(cabecalho)) ==
           (ssize_t)sizeof(cabecalho));
    errno = 0;
    assert(recv_frame(canais[1], &recebido) == -1);
    assert(errno == EPROTO);
    close(canais[0]);
    close(canais[1]);
}

static void testar_tamanho_payload_invalido(void)
{
    int canais[2];
    const uint8_t cabecalho[] = {
        'D', 'S', 'U', 'S', 1u, MSG_MUNI_SERVICE,
        0u, 0u, 0u, 3u
    };
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(write(canais[0], cabecalho, sizeof(cabecalho)) ==
           (ssize_t)sizeof(cabecalho));
    errno = 0;
    assert(recv_frame(canais[1], &recebido) == -1);
    assert(errno == EMSGSIZE);
    close(canais[0]);
    close(canais[1]);
}

static void testar_quadro_truncado(void)
{
    int canais[2];
    const uint8_t trecho[] = {'D', 'S', 'U'};
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(write(canais[0], trecho, sizeof(trecho)) ==
           (ssize_t)sizeof(trecho));
    assert(shutdown(canais[0], SHUT_WR) == 0);
    errno = 0;
    assert(recv_frame(canais[1], &recebido) == -1);
    assert(errno == EPROTO);
    close(canais[0]);
    close(canais[1]);
}


static void testar_timeout_absoluto_de_quadro(void)
{
    int canais[2];
    const uint8_t cabecalho_parcial[] = {'D', 'S', 'U'};
    struct frame recebido;

    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, canais) == 0);
    assert(write(canais[0], cabecalho_parcial,
                 sizeof(cabecalho_parcial)) ==
           (ssize_t)sizeof(cabecalho_parcial));
    errno = 0;
    assert(recv_frame_timeout(canais[1], &recebido, 40u) == -1);
    assert(errno == ETIMEDOUT);
    close(canais[0]);
    close(canais[1]);
}

int main(void)
{
    testar_crc32_padrao();
    testar_quadro_valido();
    testar_quadro_vazio();
    testar_crc_invalido();
    testar_cabecalho_invalido();
    testar_tamanho_payload_invalido();
    testar_quadro_truncado();
    testar_timeout_absoluto_de_quadro();
    puts("test_protocol: OK");
    return 0;
}
