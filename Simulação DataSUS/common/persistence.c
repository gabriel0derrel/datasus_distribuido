#include "persistence.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static int escrever_tudo(int descritor, const unsigned char *dados, size_t tamanho)
{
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

static int ler_tudo(int descritor, unsigned char *dados, size_t tamanho)
{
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

int ensure_directory(const char *caminho)
{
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
        if (indice == 0u)
            continue;
        {
            char caractere = copia[indice];
            copia[indice] = '\0';
            if (copia[0] != '\0' && mkdir(copia, 0755) < 0 && errno != EEXIST)
                return -1;
            copia[indice] = caractere;
        }
    }
    return 0;
}

int load_file_exact(const char *caminho, void *dados, size_t tamanho)
{
    unsigned char byte_extra;
    int descritor;
    ssize_t resultado;

    descritor = open(caminho, O_RDONLY);
    if (descritor < 0)
        return errno == ENOENT ? 0 : -1;
    if (ler_tudo(descritor, dados, tamanho) < 0) {
        int erro = errno;
        close(descritor);
        errno = erro;
        return -1;
    }
    do {
        resultado = read(descritor, &byte_extra, 1u);
    } while (resultado < 0 && errno == EINTR);
    if (resultado != 0) {
        close(descritor);
        errno = EINVAL;
        return -1;
    }
    if (close(descritor) < 0)
        return -1;
    return 1;
}

static int sincronizar_diretorio_pai(const char *caminho)
{
    char diretorio[PATH_MAX];
    char *separador;
    int descritor;
    int erro;
    size_t tamanho;

    tamanho = strlen(caminho);
    if (tamanho == 0u || tamanho >= sizeof(diretorio)) {
        errno = tamanho == 0u ? EINVAL : ENAMETOOLONG;
        return -1;
    }
    memcpy(diretorio, caminho, tamanho + 1u);
    separador = strrchr(diretorio, '/');
    if (separador == NULL) {
        memcpy(diretorio, ".", 2u);
    } else if (separador == diretorio) {
        separador[1] = '\0';
    } else {
        *separador = '\0';
    }

    descritor = open(diretorio, O_RDONLY);
    if (descritor < 0)
        return -1;
    if (fsync(descritor) < 0) {
        erro = errno;
        close(descritor);
        errno = erro;
        return -1;
    }
    if (close(descritor) < 0)
        return -1;
    return 0;
}

int save_file_atomic(const char *caminho, const void *dados,
                     size_t tamanho)
{
    char temporario[PATH_MAX];
    int descritor;
    int erro;

    if (caminho == NULL || (dados == NULL && tamanho != 0u)) {
        errno = EINVAL;
        return -1;
    }
    if (snprintf(temporario, sizeof(temporario), "%s.tmp.%ld", caminho,
                 (long)getpid()) >= (int)sizeof(temporario)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    descritor = open(temporario, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (descritor < 0)
        return -1;
    if ((tamanho != 0u && escrever_tudo(descritor, dados, tamanho) < 0) ||
        fsync(descritor) < 0) {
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
    /* fsync do arquivo protege o conteúdo; fsync do diretório torna o rename
     * durável contra queda de energia ou reinicialização abrupta. */
    if (sincronizar_diretorio_pai(caminho) < 0)
        return -1;
    return 0;
}
