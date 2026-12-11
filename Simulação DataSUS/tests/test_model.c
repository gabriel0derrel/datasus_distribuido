#include "model.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

static void testar_identificador_completo(void)
{
    uint64_t id_usuario = make_user_id(UINT64_C(0x123456789abc), 31u, 319u);

    assert(user_state_id(id_usuario) == 31u);
    assert(user_municipality_id(id_usuario) == 319u);
    assert(((id_usuario >> 18u) & UINT64_C(0x3fffffffffff)) ==
           UINT64_C(0x123456789abc));
}

static void testar_limites_dos_campos(void)
{
    const uint64_t pessoa_maxima = UINT64_C(0x3fffffffffff);
    const uint64_t id_maximo = make_user_id(pessoa_maxima, 31u, 8191u);

    assert(id_maximo == UINT64_MAX);
    assert(user_state_id(id_maximo) == 31u);
    assert(user_municipality_id(id_maximo) == 8191u);
    assert(debt_index(0u, CONSULTA) == 0u);
    assert(debt_index(0u, VACINA) == 1u);
    assert(debt_index(31u, CONSULTA) == 62u);
    assert(debt_index(31u, VACINA) == 63u);
}


static void testar_configuracao_global_dos_municipios(void)
{
    unsigned int state, local, encontrado;
    uint8_t owner;
    assert(datasus_municipality_configuration_valid());
    for (state = 0u; state < MAX_STATES; ++state) {
        for (local = 0u; local < MUNICIPALITIES_PER_STATE; ++local) {
            uint16_t global_id = datasus_municipality_global_id(state, local);
            assert(global_id <= MAX_GLOBAL_MUNICIPALITY_ID);
            assert(datasus_municipality_global_id_valid(global_id));
            assert(datasus_municipality_local_index(state, global_id, &encontrado));
            assert(encontrado == local);
            assert(datasus_municipality_owner(global_id, &owner, &encontrado));
            assert(owner == state && encontrado == local);
        }
    }
    assert(!datasus_municipality_global_id_valid(8191u));
    assert(!datasus_municipality_local_index(32u, 0u, NULL));
}

int main(void)
{
    testar_identificador_completo();
    testar_limites_dos_campos();
    testar_configuracao_global_dos_municipios();
    puts("test_model: OK");
    return 0;
}
