#include "model.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    uint64_t id_usuario = make_user_id(UINT64_C(0x123456789abc),
                                           31u, 319u);

    assert(user_state_id(id_usuario) == 31u);
    assert(user_municipality_id(id_usuario) == 319u);
    assert(((id_usuario >> 18u) & UINT64_C(0x3fffffffffff)) ==
           UINT64_C(0x123456789abc));
    puts("test_model: OK");
    return 0;
}
