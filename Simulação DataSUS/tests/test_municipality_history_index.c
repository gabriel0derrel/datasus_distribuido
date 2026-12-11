#define _POSIX_C_SOURCE 200809L
#include "../municipio/municipio.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void)
{
    char diretorio[] = "/tmp/aed-municipio-index.XXXXXX";
    char caminho[PATH_MAX];
    struct estado_municipal estado;
    struct estado_municipal recarregado;
    struct registro_servico registros[2];
    struct operacao_pendente pendente;
    uint32_t id_concluido, id_pendente;
    uint32_t *indice_duplicado = NULL;
    size_t capacidade_duplicada = 0u;
    struct registro_servico duplicados[2];

    if (mkdtemp(diretorio) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    if (snprintf(caminho, sizeof(caminho), "%s/municipio.bin", diretorio) >=
        (int)sizeof(caminho)) {
        fprintf(stderr, "caminho temporário excedeu o limite\n");
        return 1;
    }
    if (datasus_transaction_id_make(301u, 1u, &id_concluido) < 0 ||
        datasus_transaction_id_make(301u, 2u, &id_pendente) < 0) {
        perror("datasus_transaction_id_make");
        return 1;
    }

    memset(&estado, 0, sizeof(estado));
    memset(registros, 0, sizeof(registros));
    estado.estoque.marca = MARCA_ESTOQUE;
    estado.estoque.versao = VERSAO_ESTOQUE;
    estado.estoque.estoque_disponivel[CONSULTA] = 48;
    estado.estoque.estoque_disponivel[VACINA] = 50;
    estado.estoque.quantidade_registros = 2u;
    estado.estoque.quantidade_pendentes = 1u;
    estado.estoque.proxima_sequencia = 3u;
    estado.estoque.proximo_id_registro = 3u;

    registros[0].id_registro = 1u;
    registros[0].id_operacao = id_concluido;
    registros[0].municipio_atendimento = 301u;
    registros[0].servico = CONSULTA;
    registros[0].status = REGISTRO_SINCRONIZADO;
    registros[1].id_registro = 2u;
    registros[1].id_operacao = id_pendente;
    registros[1].municipio_atendimento = 301u;
    registros[1].servico = VACINA;
    registros[1].status = REGISTRO_PENDENTE;
    estado.registros = malloc(sizeof(registros));
    estado.pendentes = calloc(1u, sizeof(*estado.pendentes));
    if (estado.registros == NULL || estado.pendentes == NULL) {
        perror("alocação de registros");
        return 1;
    }
    memcpy(estado.registros, registros, sizeof(registros));
    memset(&pendente, 0, sizeof(pendente));
    pendente.id_operacao = id_pendente;
    pendente.municipio_atendimento = 301u;
    pendente.servico = VACINA;
    estado.pendentes[0] = pendente;

    if (reconstruir_reservas(&estado) < 0 ||
        reconstruir_indice_registros(&estado) < 0 ||
        localizar_registro_servico(&estado, id_concluido) != &estado.registros[0] ||
        localizar_registro_servico(&estado, id_pendente) != &estado.registros[1] ||
        localizar_registro_servico(&estado, 0u) != NULL ||
        localizar_registro_servico(&estado, UINT32_C(0x7fffffff)) != NULL) {
        fprintf(stderr, "índice de histórico não localizou os IDs esperados\n");
        return 1;
    }

    duplicados[0] = registros[0];
    duplicados[1] = registros[0];
    errno = 0;
    if (construir_indice_registros(duplicados, 2u,
            &indice_duplicado, &capacidade_duplicada) == 0 ||
        errno != EEXIST || indice_duplicado != NULL ||
        capacidade_duplicada != 0u) {
        fprintf(stderr, "índice aceitou ID de transação duplicado\n");
        free(indice_duplicado);
        return 1;
    }

    if (salvar_estado_municipal(caminho, &estado) < 0) {
        perror("salvar_estado_municipal");
        return 1;
    }
    memset(&recarregado, 0, sizeof(recarregado));
    if (carregar_estado_municipal(caminho, &recarregado) < 0 ||
        recarregado.estoque.estoque_reservado[VACINA] != 1 ||
        localizar_registro_servico(&recarregado, id_concluido) !=
            &recarregado.registros[0] ||
        localizar_registro_servico(&recarregado, id_pendente) !=
            &recarregado.registros[1]) {
        perror("carregar/reconstruir índice do histórico municipal");
        return 1;
    }

    free(estado.registros);
    free(estado.pendentes);
    free(estado.indice_hash_registros);
    free(recarregado.registros);
    free(recarregado.pendentes);
    free(recarregado.indice_hash_registros);
    if (unlink(caminho) < 0 || rmdir(diretorio) < 0) {
        perror("limpeza dos arquivos temporários");
        return 1;
    }
    puts("test_municipality_history_index: OK (índice por ID, histórico independente da FIFO, reconstrução após reload e rejeição de duplicatas)");
    return 0;
}
