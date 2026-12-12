#ifndef DATASUS_PERSISTENCIA_ARQUIVOS_H
#define DATASUS_PERSISTENCIA_ARQUIVOS_H

#include <stddef.h>
#include <stdint.h>

/* quantidade aponta para o campo correspondente dentro do cabeçalho.
 * Na leitura, registros recebe a coleção alocada; na escrita, contém os dados. */
struct arquivo {
    const uint64_t *quantidade;
    size_t tamanho_registro;
    void *registros;
};

int salvar_colecoes(const char *caminho, const void *cabecalho, size_t tamanho_cabecalho, const struct arquivo *colecoes, size_t quantidade);
/* Quando validar_versao é verdadeiro, o primeiro uint32_t deve ter a versão esperada. */
int carregar_colecoes(const char *caminho, void *cabecalho, size_t tamanho_cabecalho, int validar_versao, struct arquivo *colecoes, size_t quantidade);

int criar_diretorio(const char *caminho);
/* Retorna 1 se carregou, 0 se não existe, -1 em erro. */
int carregar_arquivo(const char *caminho, unsigned char **dados, size_t *tamanho);
int carregar_arquivo_exato(const char *caminho, void *dados, size_t tamanho);
int salvar_arquivo(const char *caminho, const void *dados, size_t tamanho);
int salvar_registros(const char *caminho, const void *registros, size_t quantidade, size_t tamanho_registro);
int carregar_registros(const char *caminho, void **registros, size_t *quantidade, size_t tamanho_registro);

#endif
