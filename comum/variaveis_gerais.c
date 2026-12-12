#include "variaveis_gerais.h"

#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <sys/signalfd.h>

uint8_t estado_usuario(uint64_t id_usuario) {
    return (uint8_t)((id_usuario >> 13u) & 0x1fu);
}

uint16_t municipio_usuario(uint64_t id_usuario) {
    return (uint16_t)(id_usuario & 0x1fffu);
}

uint64_t criar_id_usuario(uint64_t codigo_pessoa, uint8_t id_estado, uint16_t id_municipio) {
    return ((codigo_pessoa & UINT64_C(0x3fffffffffff)) << 18u) | (((uint64_t)id_estado & UINT64_C(0x1f)) << 13u) | ((uint64_t)id_municipio & UINT64_C(0x1fff));
}

unsigned int indice_divida(uint8_t id_estado, enum servico servico) {
    return ((unsigned int)id_estado * QUANTIDADE_SERVICOS) + (unsigned int)servico;
}

uint32_t criar_id_transmicao(uint16_t municipio_id_global, uint32_t sequencia) {
    return (((uint32_t)municipio_id_global & UINT32_C(0x1fff)) << BITS_SEQUENCIA_TRANSMICAO) | (sequencia & MASCARA_SEQUENCIA_TRANSMICAO);
}

int abrir_sinais_encerramento(void) {
    sigset_t sinais, anteriores;
    sigemptyset(&sinais);
    sigaddset(&sinais, SIGINT);
    sigaddset(&sinais, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &sinais, &anteriores) < 0)
        return -1;
    int descritor = signalfd(-1, &sinais, SFD_CLOEXEC);
    if (descritor < 0) {
        int erro = errno;
        (void)sigprocmask(SIG_SETMASK, &anteriores, NULL);
        errno = erro;
    }
    return descritor;
}
