#include "persistencia_arquivos.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <stdint.h>
#include <unistd.h>

/* Repete a escrita de arquivo até persistir todos os bytes. */
static int escrever_tudo(int descritor, const unsigned char *dados, size_t tamanho) {
    size_t total = 0;

    while (total < tamanho) {
        ssize_t escritos = write(descritor, dados + total, tamanho - total);
        if (escritos < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (escritos == 0) {
            errno = EIO;
            return -1;
        }
        total += (size_t)escritos;
    }
    return 0;
}

/* Repete a leitura de arquivo até obter todos os bytes esperados. */
static int ler_tudo(int descritor, unsigned char *dados, size_t tamanho) {
    size_t total = 0;

    while (total < tamanho) {
        ssize_t lidos = read(descritor, dados + total, tamanho - total);
        if (lidos < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (lidos == 0) {
            errno = EIO;
            return -1;
        }
        total += (size_t)lidos;
    }
    return 0;
}

/* Cria um diretório recursivamente quando necessário para a persistência. */
int criar_diretorio(const char *caminho) {
    char copia[PATH_MAX];
    size_t tamanho;
    size_t indice;

    if (caminho == NULL || caminho[0] == '\0') {
        errno = EINVAL;
        return -1;
    }
    tamanho = strlen(caminho);
    if (tamanho >= sizeof(copia)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(copia, caminho, tamanho + 1u);

    for (indice = 1; indice <= tamanho; ++indice) {
        if (copia[indice] != '/' && copia[indice] != '\0')
            continue;
        char caractere = copia[indice];
        copia[indice] = '\0';
        if (copia[0] != '\0' && mkdir(copia, 0755) < 0 && errno != EEXIST)
            return -1;
        copia[indice] = caractere;
    }
    return 0;
}

/* Lê integralmente um arquivo já aberto e devolve seu conteúdo. */
static int ler_arquivo_aberto(int descritor, unsigned char **conteudo, size_t *tamanho) {
    struct stat informacoes;

    if (fstat(descritor, &informacoes) < 0)
        return -1;
    if (informacoes.st_size < 0 || (uintmax_t)informacoes.st_size > SIZE_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    *tamanho = (size_t)informacoes.st_size;
    *conteudo = malloc(*tamanho == 0u ? 1u : *tamanho);
    if (*conteudo == NULL)
        return -1;
    return ler_tudo(descritor, *conteudo, *tamanho);
}

/* Abre um arquivo binário e lê todo o seu conteúdo em memória. */
int carregar_arquivo(const char *caminho, unsigned char **dados, size_t *tamanho) {
    unsigned char *conteudo = NULL;
    size_t tamanho_conteudo = 0u;
    int descritor;
    int erro;

    if (caminho == NULL || dados == NULL || tamanho == NULL) {
        errno = EINVAL;
        return -1;
    }
    *dados = NULL;
    *tamanho = 0u;
    descritor = open(caminho, O_RDONLY);
    if (descritor < 0)
        return errno == ENOENT ? 0 : -1;
    erro = ler_arquivo_aberto(descritor, &conteudo, &tamanho_conteudo) < 0 ? errno : 0;
    if (close(descritor) < 0 && erro == 0)
        erro = errno;
    if (erro != 0) {
        free(conteudo);
        errno = erro;
        return -1;
    }
    *dados = conteudo;
    *tamanho = tamanho_conteudo;
    return 1;
}

/* Carrega um registro somente se o arquivo tiver exatamente o tamanho informado. */
int carregar_arquivo_exato(const char *caminho, void *dados, size_t tamanho) {
    unsigned char *conteudo;
    size_t tamanho_conteudo;
    int resultado;

    if (dados == NULL && tamanho > 0u) {
        errno = EINVAL;
        return -1;
    }
    resultado = carregar_arquivo(caminho, &conteudo, &tamanho_conteudo);
    if (resultado != 1)
        return resultado;
    if (tamanho_conteudo != tamanho) {
        free(conteudo);
        errno = EINVAL;
        return -1;
    }
    if (tamanho > 0u)
        memcpy(dados, conteudo, tamanho);
    free(conteudo);
    return 1;
}

/* Salva um registro binário substituindo o arquivo anterior de forma segura. */
int salvar_arquivo(const char *caminho, const void *dados, size_t tamanho) {
    char temporario[PATH_MAX];
    int descritor;
    int erro;

    if (caminho == NULL || dados == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (snprintf(temporario, sizeof(temporario), "%s.tmp.%ld", caminho, (long)getpid()) >= (int)sizeof(temporario)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    descritor = open(temporario, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descritor < 0)
        return -1;
    if (escrever_tudo(descritor, dados, tamanho) < 0 || fsync(descritor) < 0) {
        erro = errno;
        close(descritor);
        unlink(temporario);
        errno = erro;
        return -1;
    }
    if (close(descritor) < 0) {
        erro = errno;
        unlink(temporario);
        errno = erro;
        return -1;
    }
    if (rename(temporario, caminho) < 0) {
        erro = errno;
        unlink(temporario);
        errno = erro;
        return -1;
    }
    return 0;
}

/* Calcula o tamanho total de um cabeçalho mais suas coleções persistidas. */
static int calcular_tamanho(size_t cabecalho, const struct arquivo *colecoes, size_t quantidade, size_t *tamanho) {
    *tamanho = cabecalho;
    for (size_t i = 0; i < quantidade; ++i) {
        const struct arquivo *colecao = &colecoes[i];
        if (colecao->tamanho_registro == 0u || *colecao->quantidade > (SIZE_MAX - *tamanho) / colecao->tamanho_registro) {
            errno = EOVERFLOW;
            return -1;
        }
        *tamanho += (size_t)*colecao->quantidade * colecao->tamanho_registro;
    }
    return 0;
}

/* Salva um cabeçalho fixo e várias coleções em um mesmo arquivo binário. */
int salvar_colecoes(const char *caminho, const void *cabecalho, size_t tamanho_cabecalho, const struct arquivo *colecoes, size_t quantidade) {
    size_t tamanho, posicao = tamanho_cabecalho;
    unsigned char *conteudo;
    int resultado;

    if (calcular_tamanho(tamanho_cabecalho, colecoes, quantidade, &tamanho) < 0)
        return -1;
    conteudo = malloc(tamanho);
    if (conteudo == NULL)
        return -1;
    memcpy(conteudo, cabecalho, tamanho_cabecalho);
    for (size_t i = 0; i < quantidade; ++i) {
        size_t bytes = (size_t)*colecoes[i].quantidade * colecoes[i].tamanho_registro;
        if (bytes > 0u)
            memcpy(conteudo + posicao, colecoes[i].registros, bytes);
        posicao += bytes;
    }
    resultado = salvar_arquivo(caminho, conteudo, tamanho);
    free(conteudo);
    return resultado;
}

/* Valida o formato e separa cabeçalho e coleções de um arquivo carregado. */
static int decodificar_colecoes(const unsigned char *conteudo, size_t tamanho, void *cabecalho, size_t tamanho_cabecalho, int validar_versao, struct arquivo *colecoes, size_t quantidade) {
    size_t esperado, posicao = tamanho_cabecalho;

    if (tamanho < tamanho_cabecalho || (validar_versao && (tamanho_cabecalho < sizeof(uint32_t) || memcmp(conteudo, cabecalho, sizeof(uint32_t)) != 0))) {
        errno = EINVAL;
        return -1;
    }
    memcpy(cabecalho, conteudo, tamanho_cabecalho);
    if (calcular_tamanho(tamanho_cabecalho, colecoes, quantidade, &esperado) < 0)
        return -1;
    if (tamanho != esperado) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 0; i < quantidade; ++i) {
        size_t bytes = (size_t)*colecoes[i].quantidade * colecoes[i].tamanho_registro;
        if (bytes > 0u) {
            colecoes[i].registros = malloc(bytes);
            if (colecoes[i].registros == NULL)
                return -1;
            memcpy(colecoes[i].registros, conteudo + posicao, bytes);
        }
        posicao += bytes;
    }
    return 0;
}

/* Abre um arquivo composto e restaura cabeçalho e coleções persistidas. */
int carregar_colecoes(const char *caminho, void *cabecalho, size_t tamanho_cabecalho, int validar_versao, struct arquivo *colecoes, size_t quantidade) {
    unsigned char *conteudo;
    size_t tamanho;
    int resultado = carregar_arquivo(caminho, &conteudo, &tamanho);

    for (size_t i = 0; i < quantidade; ++i)
        colecoes[i].registros = NULL;
    if (resultado != 1)
        return resultado;
    resultado = decodificar_colecoes(conteudo, tamanho, cabecalho, tamanho_cabecalho, validar_versao, colecoes, quantidade);
    int erro = errno;
    free(conteudo);
    if (resultado < 0) {
        for (size_t i = 0; i < quantidade; ++i) {
            free(colecoes[i].registros);
            colecoes[i].registros = NULL;
        }
        errno = erro;
        return -1;
    }
    return 1;
}

struct registros {
    uint32_t versao;
    uint64_t tamanho_registro;
    uint64_t quantidade;
};

/* Persiste uma quantidade variável de registros de tamanho fixo. */
int salvar_registros(const char *caminho, const void *registros, size_t quantidade, size_t tamanho_registro) {
    struct registros cabecalho = {1u, tamanho_registro, quantidade};
    struct arquivo colecao = { &cabecalho.quantidade, tamanho_registro, (void *)registros };
    if (quantidade > 0u && registros == NULL) {
        errno = EINVAL;
        return -1;
    }
    return salvar_colecoes(caminho, &cabecalho, sizeof(cabecalho), &colecao, 1u);
}

/* Recupera registros de tamanho fixo de um arquivo dedicado. */
int carregar_registros(const char *caminho, void **registros, size_t *quantidade, size_t tamanho_registro) {
    if (caminho == NULL || registros == NULL || quantidade == NULL || tamanho_registro == 0u) {
        errno = EINVAL;
        return -1;
    }
    struct registros cabecalho = {1u, tamanho_registro, 0u};
    struct arquivo colecao = {&cabecalho.quantidade, tamanho_registro, NULL};
    int resultado = carregar_colecoes(caminho, &cabecalho, sizeof(cabecalho), 1, &colecao, 1u);
    *registros = NULL;
    *quantidade = 0u;
    if (resultado != 1)
        return resultado;
    if (cabecalho.tamanho_registro != tamanho_registro) {
        free(colecao.registros);
        errno = EINVAL;
        return -1;
    }
    *registros = colecao.registros;
    *quantidade = (size_t)cabecalho.quantidade;
    return 1;
}
