#include "municipio.h"

#include "model.h"
#include "persistence.h"
#include "protocol.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MARCA_ESTOQUE UINT32_C(0x4d554e31)
#define TAMANHO_LINHA_CSV 512u

struct estoque_municipal {
    uint32_t marca;
    uint32_t consultas;
    uint32_t vacinas;
};

static uint32_t *contador_servico(struct estoque_municipal *estoque,
                                  enum servico servico)
{
    return servico == CONSULTA ? &estoque->consultas : &estoque->vacinas;
}

static const char *nome_servico(enum servico servico)
{
    return servico == CONSULTA ? "consulta" : "vacina";
}

static int salvar_estoque(const char *caminho,
                          const struct estoque_municipal *estoque)
{
    return save_file_atomic(caminho, estoque, sizeof(*estoque));
}

static int carregar_estoque(const char *caminho,
                            struct estoque_municipal *estoque)
{
    int resultado = load_file_exact(caminho, estoque, sizeof(*estoque));
    if (resultado == 0) {
        estoque->marca = MARCA_ESTOQUE;
        estoque->consultas = INITIAL_MUNICIPALITY_QUOTA;
        estoque->vacinas = INITIAL_MUNICIPALITY_QUOTA;
        return salvar_estoque(caminho, estoque);
    }
    if (resultado < 0)
        return -1;
    if (estoque->marca != MARCA_ESTOQUE) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int validar_id_usuario(uint64_t id_usuario)
{
    uint8_t estado_origem = user_state_id(id_usuario);
    uint16_t municipio_origem = user_municipality_id(id_usuario);

    return municipio_origem < MAX_MUNICIPALITIES &&
           municipio_origem / MUNICIPALITIES_PER_STATE == estado_origem;
}

static int registrar_no_estado(int descritor_rpc, uint64_t id_usuario,
                               uint16_t codigo_municipio,
                               enum servico servico)
{
    uint8_t corpo[11];
    struct frame resposta;
    int recebido;
    int aceito;

    write_u64(corpo, id_usuario);
    corpo[8] = (uint8_t)servico;
    write_u16(corpo + 9, codigo_municipio);
    if (send_frame(descritor_rpc, MSG_MUNI_SERVICE,
                      corpo, sizeof(corpo)) < 0)
        return -1;
    recebido = recv_frame(descritor_rpc, &resposta);
    if (recebido != 1)
        return -1;
    aceito = resposta.type == MSG_MUNI_SERVICE_ACK &&
             resposta.length == 1u && resposta.body[0] == 1u;
    free_frame(&resposta);
    return aceito ? 0 : -1;
}

static int realizar_atendimento(int descritor_rpc, uint8_t codigo_estado,
                                uint16_t codigo_municipio,
                                struct estoque_municipal *estoque,
                                const char *caminho_estoque,
                                uint64_t id_usuario, enum servico servico)
{
    uint32_t *contador = contador_servico(estoque, servico);
    uint32_t anterior;

    if (*contador == 0u) {
        printf("[Estado %u, município %u] %s indisponível para o usuário "
               "%" PRIu64 ".\n", codigo_estado, codigo_municipio,
               nome_servico(servico), id_usuario);
        fflush(stdout);
        return 0;
    }
    if (!validar_id_usuario(id_usuario)) {
        fprintf(stderr, "[Município %u] ID de usuário inválido: %" PRIu64
                ".\n", codigo_municipio, id_usuario);
        return -1;
    }

    anterior = *contador;
    --(*contador);
    if (salvar_estoque(caminho_estoque, estoque) < 0) {
        *contador = anterior;
        perror("Não foi possível persistir o estoque municipal");
        return -1;
    }

    if (user_state_id(id_usuario) != codigo_estado ||
        user_municipality_id(id_usuario) != codigo_municipio) {
        if (registrar_no_estado(descritor_rpc, id_usuario, codigo_municipio,
                                servico) < 0) {
            *contador = anterior;
            if (salvar_estoque(caminho_estoque, estoque) < 0)
                perror("Falha ao restaurar o estoque após erro de RPC");
            fprintf(stderr, "[Município %u] não foi possível registrar o "
                    "atendimento no Estado.\n", codigo_municipio);
            return -1;
        }
    }

    printf("[Estado %u, município %u] %s realizada para o usuário "
           "%" PRIu64 "; saldo: %" PRIu32 ".\n", codigo_estado,
           codigo_municipio, nome_servico(servico), id_usuario, *contador);
    fflush(stdout);
    return 0;
}

static char *aparar_espacos(char *texto)
{
    char *fim;

    while (isspace((unsigned char)*texto))
        ++texto;
    fim = texto + strlen(texto);
    while (fim > texto && isspace((unsigned char)fim[-1]))
        --fim;
    *fim = '\0';
    return texto;
}

static int interpretar_servico(char *texto, enum servico *servico)
{
    char *limpo = aparar_espacos(texto);
    char *cursor;

    for (cursor = limpo; *cursor != '\0'; ++cursor)
        *cursor = (char)tolower((unsigned char)*cursor);
    if (strcmp(limpo, "consulta") == 0 || strcmp(limpo, "consultas") == 0 ||
        strcmp(limpo, "1") == 0) {
        *servico = CONSULTA;
        return 0;
    }
    if (strcmp(limpo, "vacina") == 0 || strcmp(limpo, "vacinas") == 0 ||
        strcmp(limpo, "2") == 0) {
        *servico = VACINA;
        return 0;
    }
    return -1;
}

static int processar_linha_csv(int descritor_rpc, uint8_t codigo_estado,
                               uint16_t codigo_municipio,
                               struct estoque_municipal *estoque,
                               const char *caminho_estoque, char *linha,
                               unsigned long numero_linha)
{
    char *separador;
    char *texto_id;
    char *fim_id;
    char *texto_servico;
    unsigned long long id_convertido;
    enum servico servico;

    texto_id = aparar_espacos(linha);
    if (*texto_id == '\0' || *texto_id == '#')
        return 0;
    separador = strchr(texto_id, ',');
    if (separador == NULL) {
        fprintf(stderr, "[Município %u] CSV linha %lu sem vírgula.\n",
                codigo_municipio, numero_linha);
        return -1;
    }
    *separador = '\0';
    texto_id = aparar_espacos(texto_id);
    texto_servico = aparar_espacos(separador + 1);
    if (strchr(texto_servico, ',') != NULL) {
        fprintf(stderr, "[Município %u] CSV linha %lu possui colunas extras.\n",
                codigo_municipio, numero_linha);
        return -1;
    }
    if (strcasecmp(texto_id, "user_id") == 0)
        return 0;

    errno = 0;
    id_convertido = strtoull(texto_id, &fim_id, 10);
    if (errno == ERANGE || texto_id[0] == '\0' || *fim_id != '\0' ||
        interpretar_servico(texto_servico, &servico) < 0) {
        fprintf(stderr, "[Município %u] CSV linha %lu inválida.\n",
                codigo_municipio, numero_linha);
        return -1;
    }
    return realizar_atendimento(descritor_rpc, codigo_estado,
                                codigo_municipio, estoque, caminho_estoque,
                                (uint64_t)id_convertido, servico);
}

static void consumir_csv(int descritor_rpc, uint8_t codigo_estado,
                         uint16_t codigo_municipio,
                         struct estoque_municipal *estoque,
                         const char *caminho_csv, const char *caminho_estoque)
{
    FILE *arquivo;
    char linha[TAMANHO_LINHA_CSV];
    unsigned long numero_linha = 0;

    arquivo = fopen(caminho_csv, "r");
    if (arquivo == NULL) {
        if (errno != ENOENT)
            perror(caminho_csv);
        return;
    }
    while (fgets(linha, sizeof(linha), arquivo) != NULL) {
        size_t tamanho;
        ++numero_linha;
        tamanho = strlen(linha);
        if (tamanho > 0u && linha[tamanho - 1u] != '\n' && !feof(arquivo)) {
            int caractere;
            while ((caractere = fgetc(arquivo)) != '\n' && caractere != EOF)
                ;
            fprintf(stderr, "[Município %u] CSV linha %lu excede o limite.\n",
                    codigo_municipio, numero_linha);
            continue;
        }
        (void)processar_linha_csv(descritor_rpc, codigo_estado,
                                  codigo_municipio, estoque, caminho_estoque,
                                  linha, numero_linha);
    }
    if (ferror(arquivo))
        perror(caminho_csv);
    fclose(arquivo);
}

int executar_municipio(int descritor_rpc, uint8_t codigo_estado,
                       uint16_t codigo_municipio, const char *caminho_csv,
                       const char *caminho_estoque)
{
    struct estoque_municipal estoque;

    if (carregar_estoque(caminho_estoque, &estoque) < 0) {
        perror("Não foi possível carregar o estoque municipal");
        return 1;
    }
    consumir_csv(descritor_rpc, codigo_estado, codigo_municipio, &estoque,
                 caminho_csv, caminho_estoque);

    for (;;) {
        struct frame requisicao;
        int recebido = recv_frame(descritor_rpc, &requisicao);
        if (recebido == 0)
            break;
        if (recebido < 0) {
            perror("Falha na RPC municipal");
            break;
        }
        if (requisicao.type == MSG_STATE_SHUTDOWN) {
            free_frame(&requisicao);
            break;
        }
        if (requisicao.type == MSG_STATE_MUNI_ALLOCATION &&
            requisicao.length == 8u) {
            struct estoque_municipal novo_estoque = estoque;
            uint8_t confirmacao = 0u;
            novo_estoque.consultas = read_u32(requisicao.body);
            novo_estoque.vacinas = read_u32(requisicao.body + 4);
            if (salvar_estoque(caminho_estoque, &novo_estoque) == 0) {
                estoque = novo_estoque;
                confirmacao = 1u;
                printf("[Estado %u, município %u] cotas atualizadas: "
                       "%" PRIu32 " consultas, %" PRIu32 " vacinas.\n",
                       codigo_estado, codigo_municipio, estoque.consultas,
                       estoque.vacinas);
                fflush(stdout);
            } else {
                perror("Não foi possível persistir as novas cotas");
            }
            (void)send_frame(descritor_rpc, MSG_MUNI_ALLOCATION_ACK,
                                &confirmacao, sizeof(confirmacao));
        }
        free_frame(&requisicao);
    }
    return 0;
}
