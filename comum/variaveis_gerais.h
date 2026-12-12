#ifndef DATASUS_VARIAVEIS_GERAIS_H
#define DATASUS_VARIAVEIS_GERAIS_H

#include <stdint.h>

#define LIMITE_ESTADOS 32u
#define MUNICIPIOS_POR_ESTADO 10u
#define LIMITE_MUNICIPIOS (LIMITE_ESTADOS * MUNICIPIOS_POR_ESTADO)
#define QUANTIDADE_SERVICOS 2u
#define COTA_INICIAL_ESTADO 500u
#define COTA_INICIAL_MUNICIPIO 50u
#define TAMANHO_VETOR_DIVIDAS (LIMITE_ESTADOS * QUANTIDADE_SERVICOS)
#define BITS_CODIGO_MUNICIPIO 13u
#define BITS_CODIGO_ESTADO 5u
#define BITS_SEQUENCIA_TRANSMICAO 19u
#define MASCARA_SEQUENCIA_TRANSMICAO UINT32_C(0x7ffff)

enum servico {
    CONSULTA = 0,
    VACINA = 1
};

enum situacao_transmicao {
    TRANSMICAO_PENDENTE = 0,
    TRANSMICAO_CONCLUIDA = 1,
    TRANSMICAO_REJEITADA = 2
};

/* Campos do ID, da esquerda para a direita: pessoa[46], estado[5], município[13]. */
uint8_t estado_usuario(uint64_t id_usuario);
uint16_t municipio_usuario(uint64_t id_usuario);
uint64_t criar_id_usuario(uint64_t codigo_pessoa, uint8_t id_estado, uint16_t id_municipio);
unsigned int indice_divida(uint8_t id_estado, enum servico servico);
uint32_t criar_id_transmicao(uint16_t municipio_id_global, uint32_t sequencia);

/* Permite que o laço monitore SIGINT e SIGTERM com poll(). */
int abrir_sinais_encerramento(void);

#endif
