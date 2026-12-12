#ifndef DATASUS_PERSISTENCIA_ARQUIVOS_H
#define DATASUS_PERSISTENCIA_ARQUIVOS_H

#include <stddef.h>
#include <stdint.h>

struct arquivo {
    const uint64_t *quantidade; // aponta para a contagem no cabeçalho
    size_t tamanho_registro;
    void *registros; // fornecidos na escrita, alocados na leitura
};

int salvar_colecoes(const char *caminho, const void *cabecalho, size_t tamanho_cabecalho, const struct arquivo *colecoes, size_t quantidade);
// versão opcional no uint32_t inicial
int carregar_colecoes(const char *caminho, void *cabecalho, size_t tamanho_cabecalho, int validar_versao, struct arquivo *colecoes, size_t quantidade);

int criar_diretorio(const char *caminho);
// 1 lido, 0 ausente, -1 erro
int carregar_arquivo(const char *caminho, unsigned char **dados, size_t *tamanho);
int carregar_arquivo_exato(const char *caminho, void *dados, size_t tamanho);
int salvar_arquivo(const char *caminho, const void *dados, size_t tamanho);
int salvar_registros(const char *caminho, const void *registros, size_t quantidade, size_t tamanho_registro);
int carregar_registros(const char *caminho, void **registros, size_t *quantidade, size_t tamanho_registro);

#endif
