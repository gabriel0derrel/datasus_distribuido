#ifndef DATASUS_MUNICIPIO_H
#define DATASUS_MUNICIPIO_H

#include <stdint.h>
#include <sys/types.h>

int executar_municipio(int canal_pronto, uint8_t codigo_estado,
                       uint16_t codigo_municipio, pid_t pid_estado,
                       const char *caminho_csv,
                       const char *caminho_estoque);

#endif
