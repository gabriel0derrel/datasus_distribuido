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

int ensure_directory(const char *caminho) {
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

static int ler_imagem(int descritor, unsigned char **imagem, size_t *tamanho) {
    struct stat informacoes;

    if (fstat(descritor, &informacoes) < 0)
        return -1;
    if (informacoes.st_size < 0 || (uintmax_t)informacoes.st_size > SIZE_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    *tamanho = (size_t)informacoes.st_size;
    *imagem = malloc(*tamanho == 0u ? 1u : *tamanho);
    if (*imagem == NULL)
        return -1;
    return ler_tudo(descritor, *imagem, *tamanho);
}

int load_file(const char *caminho, unsigned char **dados, size_t *tamanho) {
    unsigned char *imagem = NULL;
    size_t tamanho_imagem = 0u;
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
    erro = ler_imagem(descritor, &imagem, &tamanho_imagem) < 0 ? errno : 0;
    if (close(descritor) < 0 && erro == 0)
        erro = errno;
    if (erro != 0) {
        free(imagem);
        errno = erro;
        return -1;
    }
    *dados = imagem;
    *tamanho = tamanho_imagem;
    return 1;
}

int load_file_exact(const char *caminho, void *dados, size_t tamanho) {
    unsigned char *imagem;
    size_t tamanho_imagem;
    int resultado;

    if (dados == NULL && tamanho > 0u) {
        errno = EINVAL;
        return -1;
    }
    resultado = load_file(caminho, &imagem, &tamanho_imagem);
    if (resultado != 1)
        return resultado;
    if (tamanho_imagem != tamanho) {
        free(imagem);
        errno = EINVAL;
        return -1;
    }
    if (tamanho > 0u)
        memcpy(dados, imagem, tamanho);
    free(imagem);
    return 1;
}

int save_file_atomic(const char *caminho, const void *dados, size_t tamanho) {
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

static int calcular_tamanho(size_t cabecalho, const struct colecao_arquivo *colecoes, size_t quantidade, size_t *tamanho) {
    *tamanho = cabecalho;
    for (size_t i = 0; i < quantidade; ++i) {
        const struct colecao_arquivo *colecao = &colecoes[i];
        if (colecao->tamanho_registro == 0u || *colecao->quantidade > (SIZE_MAX - *tamanho) / colecao->tamanho_registro) {
            errno = EOVERFLOW;
            return -1;
        }
        *tamanho += (size_t)*colecao->quantidade * colecao->tamanho_registro;
    }
    return 0;
}

int salvar_colecoes(const char *caminho, const void *cabecalho, size_t tamanho_cabecalho, const struct colecao_arquivo *colecoes, size_t quantidade) {
    size_t tamanho, posicao = tamanho_cabecalho;
    unsigned char *imagem;
    int resultado;

    if (calcular_tamanho(tamanho_cabecalho, colecoes, quantidade, &tamanho) < 0)
        return -1;
    imagem = malloc(tamanho);
    if (imagem == NULL)
        return -1;
    memcpy(imagem, cabecalho, tamanho_cabecalho);
    for (size_t i = 0; i < quantidade; ++i) {
        size_t bytes = (size_t)*colecoes[i].quantidade * colecoes[i].tamanho_registro;
        if (bytes > 0u)
            memcpy(imagem + posicao, colecoes[i].registros, bytes);
        posicao += bytes;
    }
    resultado = save_file_atomic(caminho, imagem, tamanho);
    free(imagem);
    return resultado;
}

static int decodificar_colecoes(const unsigned char *imagem, size_t tamanho, void *cabecalho, size_t tamanho_cabecalho, struct colecao_arquivo *colecoes, size_t quantidade) {
    size_t esperado, posicao = tamanho_cabecalho;

    if (tamanho_cabecalho < 2u * sizeof(uint32_t) || tamanho < tamanho_cabecalho || memcmp(imagem, cabecalho, 2u * sizeof(uint32_t)) != 0) {
        errno = EINVAL;
        return -1;
    }
    memcpy(cabecalho, imagem, tamanho_cabecalho);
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
            memcpy(colecoes[i].registros, imagem + posicao, bytes);
        }
        posicao += bytes;
    }
    return 0;
}

int carregar_colecoes(const char *caminho, void *cabecalho, size_t tamanho_cabecalho, struct colecao_arquivo *colecoes, size_t quantidade) {
    unsigned char *imagem;
    size_t tamanho;
    int resultado = load_file(caminho, &imagem, &tamanho);

    for (size_t i = 0; i < quantidade; ++i)
        colecoes[i].registros = NULL;
    if (resultado != 1)
        return resultado;
    resultado = decodificar_colecoes(imagem, tamanho, cabecalho, tamanho_cabecalho, colecoes, quantidade);
    int erro = errno;
    free(imagem);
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

struct cabecalho_registros {
    uint32_t marca;
    uint32_t versao;
    uint64_t tamanho_registro;
    uint64_t quantidade;
};

int save_records_atomic(const char *caminho, uint32_t marca, const void *registros, size_t quantidade, size_t tamanho_registro) {
    struct cabecalho_registros cabecalho = {marca, 1u, tamanho_registro, quantidade};
    struct colecao_arquivo colecao = { &cabecalho.quantidade, tamanho_registro, (void *)registros };
    if (quantidade > 0u && registros == NULL) {
        errno = EINVAL;
        return -1;
    }
    return salvar_colecoes(caminho, &cabecalho, sizeof(cabecalho), &colecao, 1u);
}

int load_records(const char *caminho, uint32_t marca, void **registros, size_t *quantidade, size_t tamanho_registro) {
    if (caminho == NULL || registros == NULL || quantidade == NULL || tamanho_registro == 0u) {
        errno = EINVAL;
        return -1;
    }
    struct cabecalho_registros cabecalho = {marca, 1u, tamanho_registro, 0u};
    struct colecao_arquivo colecao = {&cabecalho.quantidade, tamanho_registro, NULL};
    int resultado = carregar_colecoes(caminho, &cabecalho, sizeof(cabecalho), &colecao, 1u);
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
