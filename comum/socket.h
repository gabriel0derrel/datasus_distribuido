#ifndef DATASUS_SOQUETE_H
#define DATASUS_SOQUETE_H

#include <stddef.h>
#include <stdint.h>

int abrir_servidor_tcp(const char *endereco, uint16_t porta, int fila_espera); // federação escuta por tcp
// estado conecta usando endereço e porta locais
int conectar_tcp(const char *endereco, uint16_t porta, const char *origem, uint16_t porta_origem);
int separar_endereco_e_porta(const char *texto, char *endereco, size_t capacidade_endereco, uint16_t *porta);

#endif
