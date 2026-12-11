#ifndef DATASUS_MODEL_H
#define DATASUS_MODEL_H

#include <stdint.h>
#include "municipality_config.h"

#define MAX_STATES 32u
#define MUNICIPALITIES_PER_STATE 10u
#define MAX_MUNICIPALITIES (MAX_STATES * MUNICIPALITIES_PER_STATE) /* quantidade total */
#define MAX_GLOBAL_MUNICIPALITY_ID 8191u
#define SERVICE_COUNT 2u
#define INITIAL_STATE_QUOTA 500u
#define INITIAL_MUNICIPALITY_QUOTA 50u
#define DEBT_TABLE_SIZE (MAX_STATES * SERVICE_COUNT)

enum servico {
    CONSULTA = 0,
    VACINA = 1
};

/* Campos do ID, da esquerda para a direita: pessoa[46], estado[5], município[13]. */
static inline uint8_t user_state_id(uint64_t user_id)
{
    return (uint8_t)((user_id >> 13u) & 0x1fu);
}

static inline uint16_t user_municipality_id(uint64_t user_id)
{
    return (uint16_t)(user_id & 0x1fffu);
}

static inline uint64_t make_user_id(uint64_t person_code, uint8_t state_id,
                                    uint16_t municipality_id)
{
    return ((person_code & UINT64_C(0x3fffffffffff)) << 18u) |
           (((uint64_t)state_id & UINT64_C(0x1f)) << 13u) |
           ((uint64_t)municipality_id & UINT64_C(0x1fff));
}

static inline unsigned int debt_index(uint8_t state_id, enum servico service)
{
    return ((unsigned int)state_id * SERVICE_COUNT) + (unsigned int)service;
}

#endif
