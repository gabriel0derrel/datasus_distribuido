#ifndef DATASUS_PERSISTENCE_H
#define DATASUS_PERSISTENCE_H

#include <stddef.h>
#include <stdint.h>

/* O cabeçalho começa por marca e versão (dois uint32_t).
 * quantidade aponta para o campo correspondente dentro desse cabeçalho.
 * Na leitura, registros recebe a coleção alocada; na escrita, contém os dados. */
struct colecao_arquivo {
    const uint64_t *quantidade;
    size_t tamanho_registro;
    void *registros;
};

int salvar_colecoes(const char *caminho, const void *cabecalho,
                    size_t tamanho_cabecalho,
                    const struct colecao_arquivo *colecoes, size_t quantidade);
int carregar_colecoes(const char *caminho, void *cabecalho,
                      size_t tamanho_cabecalho,
                      struct colecao_arquivo *colecoes, size_t quantidade);

int ensure_directory(const char *path);
/* Retorna 1 se carregou, 0 se não existe, -1 em erro. */
int load_file(const char *path, unsigned char **data, size_t *size);
int load_file_exact(const char *path, void *buffer, size_t size);
int save_file_atomic(const char *path, const void *buffer, size_t size);
int save_records_atomic(const char *path, uint32_t marker,
                        const void *records, size_t count,
                        size_t record_size);
int load_records(const char *path, uint32_t marker, void **records,
                 size_t *count, size_t record_size);

#endif
