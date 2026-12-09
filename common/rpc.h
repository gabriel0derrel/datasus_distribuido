#ifndef DATASUS_RPC_H
#define DATASUS_RPC_H

#include <stdint.h>

#define RPC_PROGRAMA_ESTADO(id) (UINT32_C(0x30000000) + (id))
#define RPC_PROGRAMA_MUNICIPIO(id) (UINT32_C(0x20000000) + (id))

typedef int (*atendimento_rpc)(uint32_t procedimento,
                              const uint8_t *pedido, uint32_t tamanho_pedido,
                              uint8_t *resposta, uint32_t *tamanho_resposta);

int rpc_iniciar(uint32_t programa, atendimento_rpc atender);
int rpc_descritor(void);
void rpc_atender(void);
/* Fecha a cópia herdada pelo fork sem retirar o registro do processo pai. */
void rpc_fechar_copia(void);
void rpc_encerrar(void);
int rpc_chamar(uint32_t programa, uint32_t procedimento,
               const void *pedido, uint32_t tamanho_pedido,
               void *resposta, uint32_t tamanho_resposta, unsigned int segundos);

#endif
