#ifndef DATASUS_PERSISTENCE_H
#define DATASUS_PERSISTENCE_H

#include <stddef.h>

int ensure_directory(const char *path);
/* Retorna 1 se carregou, 0 se não existe, -1 em erro. */
int load_file_exact(const char *path, void *buffer, size_t size);
int save_file_atomic(const char *path, const void *buffer, size_t size);

#endif
