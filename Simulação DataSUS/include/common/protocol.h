#ifndef DATASUS_PROTOCOL_H
#define DATASUS_PROTOCOL_H

#include <stdint.h>

#define MAX_FRAME_BODY_SIZE 4096u

enum message_type {
    /* Cadastro Estado -> Federação: id[1], porta[2], tamanho do endereço[1], endereço. */
    MSG_FED_REGISTER = 1,
    MSG_FED_REGISTER_ACK = 2,
    MSG_FED_HELLO = 3,
    MSG_FED_HELLO_ACK = 4,
    MSG_FED_TABLE_REQUEST = 5,
    MSG_STATE_DEBT_TABLE = 6,
    MSG_FED_ALLOCATION = 7,
    MSG_STATE_ALLOCATION_ACK = 8,
    MSG_MUNI_SERVICE = 16,
    MSG_MUNI_SERVICE_ACK = 17,
    MSG_STATE_MUNI_ALLOCATION = 18,
    MSG_MUNI_ALLOCATION_ACK = 19,
    MSG_STATE_SHUTDOWN = 20
};

struct frame {
    uint8_t type;
    uint32_t length;
    uint8_t *body;
};

/* Quadro: assinatura[4], versão[1], tipo[1], tamanho[4], CRC32[4], corpo. */
/* Retorna 0 em caso de sucesso e -1 em caso de falha. */
int send_frame(int fd, uint8_t type, const void *body, uint32_t length);
/* Retorna 1 em sucesso, 0 em EOF limpo e -1 em erro de I/O ou CRC. */
int recv_frame(int fd, struct frame *frame);
int recv_frame_timeout(int fd, struct frame *frame, unsigned int timeout_ms);
void free_frame(struct frame *frame);

uint16_t read_u16(const uint8_t *data);
uint32_t read_u32(const uint8_t *data);
uint64_t read_u64(const uint8_t *data);
void write_u16(uint8_t *data, uint16_t value);
void write_u32(uint8_t *data, uint32_t value);
void write_u64(uint8_t *data, uint64_t value);
uint32_t protocol_crc32(const uint8_t *data, uint32_t length);

#endif
