#ifndef DATASUS_MENSAGENS_BINARIAS_H
#define DATASUS_MENSAGENS_BINARIAS_H

#include <stdint.h>

#define TAMANHO_MAXIMO_CORPO (1024u * 1024u)

enum tipo_mensagem {
    MSG_CADASTRO_ESTADO = 1, // id[1], porta[2], tamanho[1], endereço
    MSG_CONFIRMACAO_CADASTRO = 2,
    MSG_SOLICITACAO_RELATORIO = 5,
    MSG_RELATORIO_ESTADUAL = 6, // dívidas estaduais, débitos municipais e obrigações
    MSG_COMPENSACAO_FEDERACAO = 7, // estoque estadual, déficit e débitos por município
    MSG_CONFIRMACAO_COMPENSACAO = 8, // acusa o recebimento pelo estado
    MSG_PEDIDO_MUNICIPAL = 16,
    MSG_REPOSICAO_MUNICIPAL = 18, // novos estoques e obrigações do município
    MSG_CONSULTA_TRANSMICAO = 21 // consulta o resultado de pedido já enviado
};

struct quadro { // na rede, assinatura[4], versão[1], tipo[1], tamanho[4], crc32[4], corpo
    uint8_t tipo;
    uint32_t tamanho;
    uint8_t *corpo;
};

int enviar_quadro(int descritor, uint8_t tipo, const void *corpo, uint32_t tamanho); // 0 sucesso, -1 falha
int receber_quadro(int descritor, struct quadro *quadro_recebido); // 1 quadro, 0 fim limpo, -1 erro
void liberar_quadro(struct quadro *quadro_recebido);

uint32_t calcular_crc32(const uint8_t *dados, uint32_t tamanho);

uint16_t ler_u16(const uint8_t *dados); // inteiros em ordem de rede
uint32_t ler_u32(const uint8_t *dados);
uint64_t ler_u64(const uint8_t *dados);
void escrever_u16(uint8_t *dados, uint16_t valor);
void escrever_u32(uint8_t *dados, uint32_t valor);
void escrever_u64(uint8_t *dados, uint64_t valor);

#endif
