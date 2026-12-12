#ifndef DATASUS_VARIAVEIS_GERAIS_H
#define DATASUS_VARIAVEIS_GERAIS_H

#include <stdint.h>

#define LIMITE_ESTADOS 32u // estados identificados por 5 bits
#define MUNICIPIOS_POR_ESTADO 10u
#define LIMITE_MUNICIPIOS (LIMITE_ESTADOS * MUNICIPIOS_POR_ESTADO)
#define QUANTIDADE_SERVICOS 2u
#define COTA_INICIAL_ESTADO 500u // base mensal por serviço no estado
#define COTA_INICIAL_MUNICIPIO 50u // base mensal por serviço no município
#define TAMANHO_VETOR_DIVIDAS (LIMITE_ESTADOS * QUANTIDADE_SERVICOS)
#define BITS_CODIGO_MUNICIPIO 13u
#define BITS_CODIGO_ESTADO 5u
#define BITS_SEQUENCIA_TRANSMICAO 19u
#define MASCARA_SEQUENCIA_TRANSMICAO UINT32_C(0x7ffff) // mantém os 19 bits inferiores

enum servico {
    CONSULTA = 0,
    VACINA = 1
};

enum situacao_transmicao {
    TRANSMICAO_PENDENTE = 0,
    TRANSMICAO_CONCLUIDA = 1,
    TRANSMICAO_REJEITADA = 2
};

uint8_t estado_usuario(uint64_t id_usuario);
uint16_t municipio_usuario(uint64_t id_usuario);
// ordem dos bits altos aos baixos, usuário[46], estado[5], município global[13]
uint64_t criar_id_usuario(uint64_t codigo_pessoa, uint8_t id_estado, uint16_t id_municipio);
unsigned int indice_divida(uint8_t id_estado, enum servico servico);
uint32_t criar_id_transmicao(uint16_t municipio_id_global, uint32_t sequencia);

int abrir_sinais_encerramento(void); // entrega sigint e sigterm ao poll

#endif
