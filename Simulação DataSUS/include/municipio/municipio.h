#ifndef DATASUS_MUNICIPIO_H
#define DATASUS_MUNICIPIO_H

#include <stdint.h>

int executar_municipio(int servidor_municipio, uint8_t codigo_estado,
                       uint16_t codigo_municipio, const char *caminho_csv,
                       const char *caminho_estoque);

#endif
