#include "protocol.h"

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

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

static void testar_crc_invalido(void)
{
    int canais[2];
    /* CRC32 de \"abc\" com corpo \"abd\": o recebimento deve rejeitá-lo. */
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

int main(void)
{
    testar_quadro_valido();
    testar_crc_invalido();
    puts("test_protocol: OK");
    return 0;
}
