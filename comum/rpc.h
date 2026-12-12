#ifndef DATASUS_RPC_H
#define DATASUS_RPC_H

#include <stdint.h>

#define RPC_PROGRAMA_ESTADO(id) (UINT32_C(0x30000000) + (id))
#define RPC_PROGRAMA_MUNICIPIO(id) (UINT32_C(0x20000000) + (id)) // programa único pelo id global municipal

typedef int (*atendimento_rpc)(uint32_t procedimento, const uint8_t *pedido, uint32_t tamanho_pedido, uint8_t *resposta, uint32_t *tamanho_resposta);

int rpc_iniciar(uint32_t programa, atendimento_rpc atender);
int rpc_descritor(void);
uint16_t rpc_porta(void);
void rpc_atender(void);
void rpc_fechar_copia(void); // fecha cópia herdada e preserva registro do pai
void rpc_encerrar(void);
int rpc_chamar(uint32_t programa, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido, void *resposta, uint32_t tamanho_resposta, unsigned int segundos);
// O descritor recebe resultados pelo poll e deve ser fechado pelo chamador.
int rpc_abrir_cliente(uint32_t programa, uint16_t porta, unsigned int segundos);
int rpc_enviar(int descritor, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido);
// 1 resposta esperada, 0 aguardando, -1 erro
int rpc_receber(int descritor, void *resposta, uint32_t tamanho_resposta);

#endif
