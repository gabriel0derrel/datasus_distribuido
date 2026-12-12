#ifndef DATASUS_MENSAGENS_BINARIAS_H
#define DATASUS_MENSAGENS_BINARIAS_H

#include <stdint.h>

#define TAMANHO_MAXIMO_CORPO (1024u * 1024u)

enum tipo_mensagem {
    /* Cadastro Estado -> Federação: id[1], porta[2], tamanho do endereço[1], endereço. */
    MSG_CADASTRO_ESTADO = 1,
    MSG_CONFIRMACAO_CADASTRO = 2,
    MSG_SOLICITACAO_RELATORIO = 5,
    MSG_RELATORIO_ESTADUAL = 6,
    MSG_COMPENSACAO_FEDERACAO = 7,
    MSG_CONFIRMACAO_COMPENSACAO = 8,
    MSG_PEDIDO_MUNICIPAL = 16,
    MSG_REPOSICAO_MUNICIPAL = 18,
    MSG_CONSULTA_TRANSMICAO = 21
};

struct quadro {
    uint8_t tipo;
    uint32_t tamanho;
    uint8_t *corpo;
};

/* Quadro: assinatura[4], versão[1], tipo[1], tamanho[4], CRC32[4], corpo. */
/* Retorna 0 em caso de sucesso e -1 em caso de falha. */
int enviar_quadro(int descritor, uint8_t tipo, const void *corpo, uint32_t tamanho);
/* Retorna 1 em sucesso, 0 em EOF limpo e -1 em erro de I/O ou CRC. */
int receber_quadro(int descritor, struct quadro *quadro_recebido);
void liberar_quadro(struct quadro *quadro_recebido);

uint32_t calcular_crc32(const uint8_t *dados, uint32_t tamanho);

uint16_t ler_u16(const uint8_t *dados);
uint32_t ler_u32(const uint8_t *dados);
uint64_t ler_u64(const uint8_t *dados);
void escrever_u16(uint8_t *dados, uint16_t valor);
void escrever_u32(uint8_t *dados, uint32_t valor);
void escrever_u64(uint8_t *dados, uint64_t valor);

#endif
