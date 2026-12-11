#include "municipio.h"

#include "model.h"
#include "persistence.h"
#include "protocol.h"
#include "domain.h"
#include "rpc/rpc_service.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MARCA_ESTOQUE UINT32_C(0x4d554e32)
#define VERSAO_ESTOQUE 8u
#define VERSAO_ESTOQUE_V7 7u
#define VERSAO_ESTOQUE_V6 6u
#define VERSAO_ESTOQUE_V5 5u
#define VERSAO_ESTOQUE_V3 3u
#define VERSAO_ESTOQUE_V2 2u
#define MARCA_ESTOQUE_LEGADO UINT32_C(0x4d554e31)
#define TAMANHO_LINHA_CSV 512u
#define MAX_SEQUENCIA_OPERACAO DATASUS_TRANSACTION_SEQUENCE_MAX
#define MAX_OPERACOES_PENDENTES 1000000u
#define MAX_REGISTROS_SERVICO 1000000u
#define FLAG_RESERVA_CICLO_ANTERIOR 1u

enum status_registro_servico {
    REGISTRO_LOCAL = 0,
    REGISTRO_PENDENTE = 1,
    REGISTRO_SINCRONIZADO = 2,
    REGISTRO_REJEITADO = 3
};

struct estoque_municipal {
    uint32_t marca;
    uint32_t versao;
    int64_t estoque_disponivel[SERVICE_COUNT];
    int64_t estoque_reservado[SERVICE_COUNT];
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
    uint32_t quantidade_registros;
    uint32_t reservado2;
    uint64_t proximo_id_registro;
    uint64_t ultimo_ciclo_repasse;
    uint32_t ultima_cota_consultas;
    uint32_t ultima_cota_vacinas;
    uint32_t obrigacoes_consultas;
    uint32_t obrigacoes_vacinas;
    uint32_t ultima_obrigacao_consultas;
    uint32_t ultima_obrigacao_vacinas;
};

/* Layout v7 (Revisão 2.7.4 anterior): estoque/reservas int64 e repasse persistido.
 * Mantido para migração; a versão 8 usa um byte reservado de cada operação
 * pendente para distinguir reservas que atravessam a virada mensal. */
struct estoque_municipal_v7 {
    uint32_t marca;
    uint32_t versao;
    int64_t estoque_disponivel[SERVICE_COUNT];
    int64_t estoque_reservado[SERVICE_COUNT];
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
    uint32_t quantidade_registros;
    uint32_t reservado2;
    uint64_t proximo_id_registro;
    uint64_t ultimo_ciclo_repasse;
    uint32_t ultima_cota_consultas;
    uint32_t ultima_cota_vacinas;
    uint32_t obrigacoes_consultas;
    uint32_t obrigacoes_vacinas;
    uint32_t ultima_obrigacao_consultas;
    uint32_t ultima_obrigacao_vacinas;
};

/* Layout v6 anterior: contadores uint32_t e reservas reconstruídas apenas
 * em memória. Mantido exclusivamente para migração para o layout v8. */
struct estoque_municipal_v6 {
    uint32_t marca;
    uint32_t versao;
    uint32_t consultas;
    uint32_t vacinas;
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
    uint32_t quantidade_registros;
    uint32_t reservado2;
    uint64_t proximo_id_registro;
    uint64_t ultimo_ciclo_repasse;
    uint32_t ultima_cota_consultas;
    uint32_t ultima_cota_vacinas;
    uint32_t obrigacoes_consultas;
    uint32_t obrigacoes_vacinas;
    uint32_t ultima_obrigacao_consultas;
    uint32_t ultima_obrigacao_vacinas;
};

/* Layout v5 anterior ao transporte/persistência das obrigações municipais. */
struct estoque_municipal_v5 {
    uint32_t marca;
    uint32_t versao;
    uint32_t consultas;
    uint32_t vacinas;
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
    uint32_t quantidade_registros;
    uint32_t reservado2;
    uint64_t proximo_id_registro;
    uint64_t ultimo_ciclo_repasse;
    uint32_t ultima_cota_consultas;
    uint32_t ultima_cota_vacinas;
};

/* Layout mantido para migrar os arquivos gerados pela versão 3. */
struct estoque_municipal_v3 {
    uint32_t marca;
    uint32_t versao;
    uint32_t consultas;
    uint32_t vacinas;
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
    uint32_t quantidade_registros;
    uint32_t reservado2;
    uint64_t proximo_id_registro;
};

/* Layout mantido somente para migrar os arquivos gerados pela versão 2. */
struct estoque_municipal_v2 {
    uint32_t marca;
    uint32_t versao;
    uint32_t consultas;
    uint32_t vacinas;
    uint32_t quantidade_pendentes;
    uint32_t reservado;
    uint64_t proxima_sequencia;
    uint64_t csv_dispositivo;
    uint64_t csv_inode;
    int64_t csv_offset;
};

struct registro_servico {
    uint64_t id_registro;
    uint32_t id_operacao;
    uint32_t reservado_id;
    uint64_t id_usuario;
    int64_t instante_unix;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t status;
    uint32_t reservado;
};

struct operacao_pendente {
    uint32_t id_operacao;
    uint32_t reservado_id;
    uint64_t id_usuario;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t reservado[5];
};

/* Layouts legados das revisões 2/3, que usavam IDs de transação uint64_t. */
struct registro_servico_legado {
    uint64_t id_registro;
    uint64_t id_operacao;
    uint64_t id_usuario;
    int64_t instante_unix;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t status;
    uint32_t reservado;
};

struct operacao_pendente_legada {
    uint64_t id_operacao;
    uint64_t id_usuario;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t reservado[5];
};

struct estado_municipal {
    struct estoque_municipal estoque;
    struct registro_servico *registros;
    struct operacao_pendente *pendentes;
    /* Índice hash reconstruído a partir do histórico persistente. Slot guarda
     * índice do registro + 1; registros locais (id_operacao == 0) não entram. */
    uint32_t *indice_hash_registros;
    size_t capacidade_indice_registros;
};

static struct estado_municipal *estado_rpc_municipal;
static char caminho_rpc_estoque[PATH_MAX];
static uint16_t codigo_rpc_municipio;
static atomic_int encerrar_municipio_rpc;
static pthread_mutex_t mutex_estado_municipal = PTHREAD_MUTEX_INITIALIZER;

static int64_t *contador_servico(struct estoque_municipal *estoque,
                                  enum servico servico)
{
    return &estoque->estoque_disponivel[(unsigned int)servico];
}

static size_t hash_id_operacao(uint32_t id_operacao, size_t mascara)
{
    uint32_t valor = id_operacao;
    valor ^= valor >> 16u;
    valor *= UINT32_C(0x7feb352d);
    valor ^= valor >> 15u;
    valor *= UINT32_C(0x846ca68b);
    valor ^= valor >> 16u;
    return (size_t)valor & mascara;
}

static int construir_indice_registros(
    const struct registro_servico *registros, uint32_t quantidade,
    uint32_t **indice_saida, size_t *capacidade_saida)
{
    size_t quantidade_indexavel = 0u;
    size_t capacidade = 8u;
    uint32_t *indice;

    if (indice_saida == NULL || capacidade_saida == NULL ||
        (quantidade != 0u && registros == NULL) ||
        quantidade > MAX_REGISTROS_SERVICO) {
        errno = EINVAL;
        return -1;
    }
    *indice_saida = NULL;
    *capacidade_saida = 0u;
    for (uint32_t i = 0u; i < quantidade; ++i)
        if (registros[i].id_operacao != 0u)
            ++quantidade_indexavel;
    if (quantidade_indexavel == 0u)
        return 0;
    if (quantidade_indexavel > SIZE_MAX / 2u) {
        errno = EOVERFLOW;
        return -1;
    }
    while (capacidade < quantidade_indexavel * 2u) {
        if (capacidade > SIZE_MAX / 2u) {
            errno = EOVERFLOW;
            return -1;
        }
        capacidade *= 2u;
    }
    indice = calloc(capacidade, sizeof(*indice));
    if (indice == NULL)
        return -1;
    for (uint32_t i = 0u; i < quantidade; ++i) {
        uint32_t id_operacao = registros[i].id_operacao;
        size_t slot;
        if (id_operacao == 0u)
            continue;
        slot = hash_id_operacao(id_operacao, capacidade - 1u);
        while (indice[slot] != 0u) {
            uint32_t anterior = indice[slot] - 1u;
            if (anterior >= i || registros[anterior].id_operacao == id_operacao) {
                free(indice);
                errno = EEXIST;
                return -1;
            }
            slot = (slot + 1u) & (capacidade - 1u);
        }
        indice[slot] = i + 1u;
    }
    *indice_saida = indice;
    *capacidade_saida = capacidade;
    return 0;
}

static int reconstruir_indice_registros(struct estado_municipal *estado)
{
    uint32_t *novo_indice = NULL;
    size_t nova_capacidade = 0u;
    if (construir_indice_registros(estado->registros,
            estado->estoque.quantidade_registros,
            &novo_indice, &nova_capacidade) < 0)
        return -1;
    free(estado->indice_hash_registros);
    estado->indice_hash_registros = novo_indice;
    estado->capacidade_indice_registros = nova_capacidade;
    return 0;
}

static struct registro_servico *localizar_registro_servico(
    struct estado_municipal *estado, uint32_t id_operacao)
{
    size_t slot;
    size_t tentativas = 0u;
    if (id_operacao == 0u || estado->indice_hash_registros == NULL ||
        estado->capacidade_indice_registros == 0u)
        return NULL;
    slot = hash_id_operacao(id_operacao,
                            estado->capacidade_indice_registros - 1u);
    while (tentativas < estado->capacidade_indice_registros) {
        uint32_t armazenado = estado->indice_hash_registros[slot];
        if (armazenado == 0u)
            return NULL;
        if (armazenado - 1u < estado->estoque.quantidade_registros &&
            estado->registros[armazenado - 1u].id_operacao == id_operacao)
            return &estado->registros[armazenado - 1u];
        slot = (slot + 1u) & (estado->capacidade_indice_registros - 1u);
        ++tentativas;
    }
    return NULL;
}

static int concluir_migracao_municipal(struct estado_municipal *estado,
                                        int resultado)
{
    if (resultado < 0)
        return -1;
    if (reconstruir_indice_registros(estado) < 0) {
        int erro = errno;
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        errno = erro;
        return -1;
    }
    return 0;
}

static int reconstruir_reservas(struct estado_municipal *estado)
{
    uint32_t i;
    memset(estado->estoque.estoque_reservado, 0,
           sizeof(estado->estoque.estoque_reservado));
    if (estado->estoque.quantidade_pendentes > 0u &&
        estado->pendentes == NULL) {
        errno = EINVAL;
        return -1;
    }
    for (i = 0u; i < estado->estoque.quantidade_pendentes; ++i) {
        uint8_t servico = estado->pendentes[i].servico;
        if (servico >= SERVICE_COUNT ||
            estado->estoque.estoque_reservado[servico] == INT64_MAX) {
            errno = EINVAL;
            return -1;
        }
        ++estado->estoque.estoque_reservado[servico];
    }
    /* Recupera snapshots da versão anterior que atravessaram um repasse
     * com cota menor que as reservas. Cada reserva persistida é uma unidade
     * ainda não consumida e precisa continuar dentro do estoque total. */
    for (i = 0u; i < SERVICE_COUNT; ++i) {
        if (estado->estoque.estoque_disponivel[i] <
            estado->estoque.estoque_reservado[i])
            estado->estoque.estoque_disponivel[i] =
                estado->estoque.estoque_reservado[i];
    }
    return 0;
}

static const char *nome_servico(enum servico servico)
{
    return servico == CONSULTA ? "consulta" : "vacina";
}

static int ler_bytes(int descritor, void *destino, size_t tamanho)
{
    size_t total = 0u;
    while (total < tamanho) {
        ssize_t lidos = read(descritor, (uint8_t *)destino + total,
                             tamanho - total);
        if (lidos < 0 && errno == EINTR)
            continue;
        if (lidos <= 0) {
            if (lidos == 0)
                errno = EIO;
            return -1;
        }
        total += (size_t)lidos;
    }
    return 0;
}

static int salvar_estado_municipal(const char *caminho,
                                   const struct estado_municipal *estado)
{
    size_t tamanho_registros;
    size_t tamanho_pendentes;
    size_t tamanho_total;
    uint8_t *buffer;
    uint8_t *cursor;
    int resultado;

    if (estado->estoque.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        estado->estoque.quantidade_registros > MAX_REGISTROS_SERVICO ||
        estado->estoque.proximo_id_registro == 0u ||
        estado->estoque.estoque_disponivel[CONSULTA] < 0 ||
        estado->estoque.estoque_disponivel[VACINA] < 0 ||
        estado->estoque.estoque_reservado[CONSULTA] < 0 ||
        estado->estoque.estoque_reservado[VACINA] < 0 ||
        estado->estoque.estoque_reservado[CONSULTA] >
            estado->estoque.estoque_disponivel[CONSULTA] ||
        estado->estoque.estoque_reservado[VACINA] >
            estado->estoque.estoque_disponivel[VACINA] ||
        (estado->estoque.quantidade_pendentes != 0u &&
         estado->pendentes == NULL) ||
        (estado->estoque.quantidade_registros != 0u &&
         estado->registros == NULL)) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_registros = (size_t)estado->estoque.quantidade_registros *
                        sizeof(*estado->registros);
    tamanho_pendentes = (size_t)estado->estoque.quantidade_pendentes *
                        sizeof(*estado->pendentes);
    if (tamanho_registros > SIZE_MAX - sizeof(estado->estoque) ||
        tamanho_pendentes > SIZE_MAX - sizeof(estado->estoque) -
                            tamanho_registros) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_total = sizeof(estado->estoque) + tamanho_registros +
                    tamanho_pendentes;
    buffer = malloc(tamanho_total);
    if (buffer == NULL)
        return -1;
    cursor = buffer;
    memcpy(cursor, &estado->estoque, sizeof(estado->estoque));
    cursor += sizeof(estado->estoque);
    if (tamanho_registros != 0u) {
        if (estado->registros == NULL) {
            free(buffer);
            errno = EINVAL;
            return -1;
        }
        memcpy(cursor, estado->registros, tamanho_registros);
        cursor += tamanho_registros;
    }
    if (tamanho_pendentes != 0u) {
        if (estado->pendentes == NULL) {
            free(buffer);
            errno = EINVAL;
            return -1;
        }
        memcpy(cursor, estado->pendentes, tamanho_pendentes);
    }
    resultado = save_file_atomic(caminho, buffer, tamanho_total);
    free(buffer);
    return resultado;
}

static int converter_id_transacao_legado(uint64_t id_legado,
                                          uint32_t *id_novo)
{
    const uint64_t mascara_sequencia = (UINT64_C(1) << 51u) - 1u;
    uint64_t municipio = id_legado >> 51u;
    uint64_t sequencia = id_legado & mascara_sequencia;

    if (id_novo == NULL || municipio >= (UINT64_C(1) << 13u) ||
        sequencia == 0u || sequencia > MAX_SEQUENCIA_OPERACAO) {
        errno = ERANGE;
        return -1;
    }
    return datasus_transaction_id_make((uint16_t)municipio,
                                        (uint32_t)sequencia, id_novo);
}

static int carregar_estado_municipal_v2(int descritor,
                                        const struct stat *informacoes,
                                        const char *caminho,
                                        struct estado_municipal *estado)
{
    struct estoque_municipal_v2 antigo;
    size_t bytes_pendentes;
    size_t tamanho_esperado;
    if ((uintmax_t)informacoes->st_size < sizeof(antigo) ||
        lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
        errno = EINVAL;
        return -1;
    }
    if (antigo.marca != MARCA_ESTOQUE ||
        antigo.versao != VERSAO_ESTOQUE_V2 ||
        antigo.proxima_sequencia == 0u ||
        antigo.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        antigo.quantidade_pendentes > MAX_OPERACOES_PENDENTES) {
        errno = EINVAL;
        return -1;
    }
    bytes_pendentes = (size_t)antigo.quantidade_pendentes *
                      sizeof(struct operacao_pendente_legada);
    tamanho_esperado = sizeof(antigo) + bytes_pendentes;
    if ((uintmax_t)informacoes->st_size != tamanho_esperado) {
        errno = EINVAL;
        return -1;
    }
    if (antigo.quantidade_pendentes != 0u) {
        struct operacao_pendente_legada *legadas =
            malloc(bytes_pendentes);
        size_t i;
        estado->pendentes = calloc(antigo.quantidade_pendentes,
                                   sizeof(*estado->pendentes));
        if (legadas == NULL || estado->pendentes == NULL) {
            free(legadas);
            free(estado->pendentes);
            estado->pendentes = NULL;
            return -1;
        }
        if (ler_bytes(descritor, legadas, bytes_pendentes) < 0) {
            free(legadas);
            free(estado->pendentes);
            estado->pendentes = NULL;
            return -1;
        }
        for (i = 0; i < antigo.quantidade_pendentes; ++i) {
            if (converter_id_transacao_legado(legadas[i].id_operacao,
                                               &estado->pendentes[i].id_operacao) < 0) {
                free(legadas);
                free(estado->pendentes);
                estado->pendentes = NULL;
                return -1;
            }
            estado->pendentes[i].id_usuario = legadas[i].id_usuario;
            estado->pendentes[i].municipio_atendimento =
                legadas[i].municipio_atendimento;
            estado->pendentes[i].servico = legadas[i].servico;
            memcpy(estado->pendentes[i].reservado, legadas[i].reservado,
                   sizeof(estado->pendentes[i].reservado));
        }
        free(legadas);
    }
    estado->estoque.marca = antigo.marca;
    estado->estoque.versao = VERSAO_ESTOQUE;
    estado->estoque.estoque_disponivel[CONSULTA] = (int64_t)antigo.consultas;
    estado->estoque.estoque_disponivel[VACINA] = (int64_t)antigo.vacinas;
    estado->estoque.quantidade_pendentes = antigo.quantidade_pendentes;
    estado->estoque.reservado = antigo.reservado;
    estado->estoque.proxima_sequencia = antigo.proxima_sequencia;
    estado->estoque.csv_dispositivo = antigo.csv_dispositivo;
    estado->estoque.csv_inode = antigo.csv_inode;
    estado->estoque.csv_offset = antigo.csv_offset;
    estado->estoque.quantidade_registros = 0u;
    estado->estoque.reservado2 = 0u;
    estado->estoque.proximo_id_registro = 1u;
    if (reconstruir_reservas(estado) < 0 ||
        salvar_estado_municipal(caminho, estado) < 0) {
        free(estado->pendentes);
        estado->pendentes = NULL;
        return -1;
    }
    return 0;
}

static int carregar_estado_municipal_v3(int descritor,
                                        const struct stat *informacoes,
                                        const char *caminho,
                                        struct estado_municipal *estado)
{
    struct estoque_municipal_v3 antigo;
    size_t bytes_registros;
    size_t bytes_pendentes;
    size_t tamanho_esperado;

    if ((uintmax_t)informacoes->st_size < sizeof(antigo) ||
        lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &antigo, sizeof(antigo)) < 0 ||
        antigo.marca != MARCA_ESTOQUE || antigo.versao != VERSAO_ESTOQUE_V3 ||
        antigo.proxima_sequencia == 0u ||
        antigo.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        antigo.proximo_id_registro == 0u ||
        antigo.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        antigo.quantidade_registros > MAX_REGISTROS_SERVICO) {
        errno = EINVAL;
        return -1;
    }

    bytes_registros = (size_t)antigo.quantidade_registros *
                      sizeof(struct registro_servico_legado);
    bytes_pendentes = (size_t)antigo.quantidade_pendentes *
                      sizeof(struct operacao_pendente_legada);
    if (bytes_registros > SIZE_MAX - sizeof(antigo) ||
        bytes_pendentes > SIZE_MAX - sizeof(antigo) - bytes_registros) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_esperado = sizeof(antigo) + bytes_registros + bytes_pendentes;
    if ((uintmax_t)informacoes->st_size != tamanho_esperado) {
        errno = EINVAL;
        return -1;
    }

    if (bytes_registros != 0u) {
        struct registro_servico_legado *legados = malloc(bytes_registros);
        size_t i;
        estado->registros = calloc(antigo.quantidade_registros,
                                   sizeof(*estado->registros));
        if (legados == NULL || estado->registros == NULL) {
            free(legados);
            goto falha;
        }
        if (ler_bytes(descritor, legados, bytes_registros) < 0) {
            free(legados);
            goto falha;
        }
        for (i = 0; i < antigo.quantidade_registros; ++i) {
            estado->registros[i].id_registro = legados[i].id_registro;
            if (converter_id_transacao_legado(legados[i].id_operacao,
                    &estado->registros[i].id_operacao) < 0) {
                free(legados);
                goto falha;
            }
            estado->registros[i].id_usuario = legados[i].id_usuario;
            estado->registros[i].instante_unix = legados[i].instante_unix;
            estado->registros[i].municipio_atendimento =
                legados[i].municipio_atendimento;
            estado->registros[i].servico = legados[i].servico;
            estado->registros[i].status = legados[i].status;
            estado->registros[i].reservado = legados[i].reservado;
        }
        free(legados);
    }
    if (bytes_pendentes != 0u) {
        struct operacao_pendente_legada *legadas = malloc(bytes_pendentes);
        size_t i;
        estado->pendentes = calloc(antigo.quantidade_pendentes,
                                   sizeof(*estado->pendentes));
        if (legadas == NULL || estado->pendentes == NULL) {
            free(legadas);
            goto falha;
        }
        if (ler_bytes(descritor, legadas, bytes_pendentes) < 0) {
            free(legadas);
            goto falha;
        }
        for (i = 0; i < antigo.quantidade_pendentes; ++i) {
            if (converter_id_transacao_legado(legadas[i].id_operacao,
                    &estado->pendentes[i].id_operacao) < 0) {
                free(legadas);
                goto falha;
            }
            estado->pendentes[i].id_usuario = legadas[i].id_usuario;
            estado->pendentes[i].municipio_atendimento =
                legadas[i].municipio_atendimento;
            estado->pendentes[i].servico = legadas[i].servico;
            memcpy(estado->pendentes[i].reservado, legadas[i].reservado,
                   sizeof(estado->pendentes[i].reservado));
        }
        free(legadas);
    }

    estado->estoque.marca = antigo.marca;
    estado->estoque.versao = VERSAO_ESTOQUE;
    estado->estoque.estoque_disponivel[CONSULTA] = (int64_t)antigo.consultas;
    estado->estoque.estoque_disponivel[VACINA] = (int64_t)antigo.vacinas;
    estado->estoque.quantidade_pendentes = antigo.quantidade_pendentes;
    estado->estoque.reservado = antigo.reservado;
    estado->estoque.proxima_sequencia = antigo.proxima_sequencia;
    estado->estoque.csv_dispositivo = antigo.csv_dispositivo;
    estado->estoque.csv_inode = antigo.csv_inode;
    estado->estoque.csv_offset = antigo.csv_offset;
    estado->estoque.quantidade_registros = antigo.quantidade_registros;
    estado->estoque.reservado2 = 0u;
    estado->estoque.proximo_id_registro = antigo.proximo_id_registro;
    estado->estoque.ultimo_ciclo_repasse = 0u;
    estado->estoque.ultima_cota_consultas = 0u;
    estado->estoque.ultima_cota_vacinas = 0u;
    if (reconstruir_reservas(estado) == 0 &&
        salvar_estado_municipal(caminho, estado) == 0)
        return 0;

falha:
    {
        int erro = errno;
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        errno = erro;
    }
    return -1;
}

static int carregar_estado_municipal_v5(int descritor,
                                         const struct stat *informacoes,
                                         const char *caminho,
                                         struct estado_municipal *estado)
{
    struct estoque_municipal_v5 antigo;
    size_t bytes_registros;
    size_t bytes_pendentes;
    size_t tamanho_esperado;
    size_t i;

    if ((uintmax_t)informacoes->st_size < sizeof(antigo) ||
        lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &antigo, sizeof(antigo)) < 0 ||
        antigo.marca != MARCA_ESTOQUE || antigo.versao != VERSAO_ESTOQUE_V5 ||
        antigo.proxima_sequencia == 0u ||
        antigo.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        antigo.proximo_id_registro == 0u ||
        antigo.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        antigo.quantidade_registros > MAX_REGISTROS_SERVICO) {
        errno = EINVAL;
        return -1;
    }
    bytes_registros = (size_t)antigo.quantidade_registros *
                      sizeof(struct registro_servico);
    bytes_pendentes = (size_t)antigo.quantidade_pendentes *
                      sizeof(struct operacao_pendente);
    if (bytes_registros > SIZE_MAX - sizeof(antigo) ||
        bytes_pendentes > SIZE_MAX - sizeof(antigo) - bytes_registros) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_esperado = sizeof(antigo) + bytes_registros + bytes_pendentes;
    if ((uintmax_t)informacoes->st_size != tamanho_esperado) {
        errno = EINVAL;
        return -1;
    }
    if (bytes_registros != 0u) {
        estado->registros = malloc(bytes_registros);
        if (estado->registros == NULL ||
            ler_bytes(descritor, estado->registros, bytes_registros) < 0)
            goto falha;
    }
    if (bytes_pendentes != 0u) {
        estado->pendentes = malloc(bytes_pendentes);
        if (estado->pendentes == NULL ||
            ler_bytes(descritor, estado->pendentes, bytes_pendentes) < 0)
            goto falha;
    }
    memset(&estado->estoque, 0, sizeof(estado->estoque));
    estado->estoque.marca = MARCA_ESTOQUE;
    estado->estoque.versao = VERSAO_ESTOQUE;
    estado->estoque.estoque_disponivel[CONSULTA] = (int64_t)antigo.consultas;
    estado->estoque.estoque_disponivel[VACINA] = (int64_t)antigo.vacinas;
    estado->estoque.quantidade_pendentes = antigo.quantidade_pendentes;
    estado->estoque.proxima_sequencia = antigo.proxima_sequencia;
    estado->estoque.csv_dispositivo = antigo.csv_dispositivo;
    estado->estoque.csv_inode = antigo.csv_inode;
    estado->estoque.csv_offset = antigo.csv_offset;
    estado->estoque.quantidade_registros = antigo.quantidade_registros;
    estado->estoque.proximo_id_registro = antigo.proximo_id_registro;
    estado->estoque.ultimo_ciclo_repasse = antigo.ultimo_ciclo_repasse;
    estado->estoque.ultima_cota_consultas = antigo.ultima_cota_consultas;
    estado->estoque.ultima_cota_vacinas = antigo.ultima_cota_vacinas;
    if (estado->estoque.ultimo_ciclo_repasse != 0u) {
        for (i = 0u; i < estado->estoque.quantidade_pendentes; ++i)
            estado->pendentes[i].reservado[0] =
                FLAG_RESERVA_CICLO_ANTERIOR;
    }
    if (reconstruir_reservas(estado) < 0 ||
        salvar_estado_municipal(caminho, estado) < 0)
        goto falha;
    return 0;

falha:
    {
        int erro = errno;
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        errno = erro;
    }
    return -1;
}

static int carregar_estado_municipal_v7(int descritor,
                                         const struct stat *informacoes,
                                         const char *caminho,
                                         struct estado_municipal *estado)
{
    struct estoque_municipal_v7 antigo;
    size_t bytes_registros;
    size_t bytes_pendentes;
    size_t tamanho_esperado;
    size_t i;

    if ((uintmax_t)informacoes->st_size < sizeof(antigo) ||
        lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &antigo, sizeof(antigo)) < 0 ||
        antigo.marca != MARCA_ESTOQUE || antigo.versao != VERSAO_ESTOQUE_V7 ||
        antigo.proxima_sequencia == 0u ||
        antigo.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        antigo.proximo_id_registro == 0u ||
        antigo.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        antigo.quantidade_registros > MAX_REGISTROS_SERVICO ||
        antigo.estoque_disponivel[CONSULTA] < 0 ||
        antigo.estoque_disponivel[VACINA] < 0 ||
        antigo.estoque_reservado[CONSULTA] < 0 ||
        antigo.estoque_reservado[VACINA] < 0 ||
        antigo.estoque_reservado[CONSULTA] >
            antigo.estoque_disponivel[CONSULTA] ||
        antigo.estoque_reservado[VACINA] >
            antigo.estoque_disponivel[VACINA]) {
        errno = EINVAL;
        return -1;
    }
    bytes_registros = (size_t)antigo.quantidade_registros *
                      sizeof(struct registro_servico);
    bytes_pendentes = (size_t)antigo.quantidade_pendentes *
                      sizeof(struct operacao_pendente);
    if (bytes_registros > SIZE_MAX - sizeof(antigo) ||
        bytes_pendentes > SIZE_MAX - sizeof(antigo) - bytes_registros) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_esperado = sizeof(antigo) + bytes_registros + bytes_pendentes;
    if ((uintmax_t)informacoes->st_size != tamanho_esperado) {
        errno = EINVAL;
        return -1;
    }
    if (bytes_registros != 0u) {
        estado->registros = malloc(bytes_registros);
        if (estado->registros == NULL ||
            ler_bytes(descritor, estado->registros, bytes_registros) < 0)
            goto falha;
    }
    if (bytes_pendentes != 0u) {
        estado->pendentes = malloc(bytes_pendentes);
        if (estado->pendentes == NULL ||
            ler_bytes(descritor, estado->pendentes, bytes_pendentes) < 0)
            goto falha;
    }

    memset(&estado->estoque, 0, sizeof(estado->estoque));
    estado->estoque.marca = MARCA_ESTOQUE;
    estado->estoque.versao = VERSAO_ESTOQUE;
    memcpy(estado->estoque.estoque_disponivel, antigo.estoque_disponivel,
           sizeof(estado->estoque.estoque_disponivel));
    estado->estoque.quantidade_pendentes = antigo.quantidade_pendentes;
    estado->estoque.proxima_sequencia = antigo.proxima_sequencia;
    estado->estoque.csv_dispositivo = antigo.csv_dispositivo;
    estado->estoque.csv_inode = antigo.csv_inode;
    estado->estoque.csv_offset = antigo.csv_offset;
    estado->estoque.quantidade_registros = antigo.quantidade_registros;
    estado->estoque.proximo_id_registro = antigo.proximo_id_registro;
    estado->estoque.ultimo_ciclo_repasse = antigo.ultimo_ciclo_repasse;
    estado->estoque.ultima_cota_consultas = antigo.ultima_cota_consultas;
    estado->estoque.ultima_cota_vacinas = antigo.ultima_cota_vacinas;
    estado->estoque.obrigacoes_consultas = antigo.obrigacoes_consultas;
    estado->estoque.obrigacoes_vacinas = antigo.obrigacoes_vacinas;
    estado->estoque.ultima_obrigacao_consultas =
        antigo.ultima_obrigacao_consultas;
    estado->estoque.ultima_obrigacao_vacinas =
        antigo.ultima_obrigacao_vacinas;

    /* O v7 não registrava a competência de cada reserva. Se já havia repasse,
     * pendências herdadas são classificadas conservadoramente como reservas
     * anteriores: uma rejeição não pode criar estoque livre extra. */
    if (antigo.ultimo_ciclo_repasse != 0u) {
        for (i = 0u; i < antigo.quantidade_pendentes; ++i)
            estado->pendentes[i].reservado[0] = FLAG_RESERVA_CICLO_ANTERIOR;
    }
    if (reconstruir_reservas(estado) < 0 ||
        salvar_estado_municipal(caminho, estado) < 0)
        goto falha;
    return 0;

falha:
    {
        int erro = errno;
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        errno = erro;
    }
    return -1;
}

static int carregar_estado_municipal_v6(int descritor,
                                         const struct stat *informacoes,
                                         const char *caminho,
                                         struct estado_municipal *estado)
{
    struct estoque_municipal_v6 antigo;
    size_t bytes_registros;
    size_t bytes_pendentes;
    size_t tamanho_esperado;
    size_t i;

    if ((uintmax_t)informacoes->st_size < sizeof(antigo) ||
        lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &antigo, sizeof(antigo)) < 0 ||
        antigo.marca != MARCA_ESTOQUE || antigo.versao != VERSAO_ESTOQUE_V6 ||
        antigo.proxima_sequencia == 0u ||
        antigo.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        antigo.proximo_id_registro == 0u ||
        antigo.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        antigo.quantidade_registros > MAX_REGISTROS_SERVICO) {
        errno = EINVAL;
        return -1;
    }
    bytes_registros = (size_t)antigo.quantidade_registros *
                      sizeof(struct registro_servico);
    bytes_pendentes = (size_t)antigo.quantidade_pendentes *
                      sizeof(struct operacao_pendente);
    if (bytes_registros > SIZE_MAX - sizeof(antigo) ||
        bytes_pendentes > SIZE_MAX - sizeof(antigo) - bytes_registros) {
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_esperado = sizeof(antigo) + bytes_registros + bytes_pendentes;
    if ((uintmax_t)informacoes->st_size != tamanho_esperado) {
        errno = EINVAL;
        return -1;
    }
    if (bytes_registros != 0u) {
        estado->registros = malloc(bytes_registros);
        if (estado->registros == NULL ||
            ler_bytes(descritor, estado->registros, bytes_registros) < 0)
            goto falha;
    }
    if (bytes_pendentes != 0u) {
        estado->pendentes = malloc(bytes_pendentes);
        if (estado->pendentes == NULL ||
            ler_bytes(descritor, estado->pendentes, bytes_pendentes) < 0)
            goto falha;
    }

    memset(&estado->estoque, 0, sizeof(estado->estoque));
    estado->estoque.marca = MARCA_ESTOQUE;
    estado->estoque.versao = VERSAO_ESTOQUE;
    estado->estoque.estoque_disponivel[CONSULTA] = (int64_t)antigo.consultas;
    estado->estoque.estoque_disponivel[VACINA] = (int64_t)antigo.vacinas;
    estado->estoque.quantidade_pendentes = antigo.quantidade_pendentes;
    estado->estoque.proxima_sequencia = antigo.proxima_sequencia;
    estado->estoque.csv_dispositivo = antigo.csv_dispositivo;
    estado->estoque.csv_inode = antigo.csv_inode;
    estado->estoque.csv_offset = antigo.csv_offset;
    estado->estoque.quantidade_registros = antigo.quantidade_registros;
    estado->estoque.proximo_id_registro = antigo.proximo_id_registro;
    estado->estoque.ultimo_ciclo_repasse = antigo.ultimo_ciclo_repasse;
    estado->estoque.ultima_cota_consultas = antigo.ultima_cota_consultas;
    estado->estoque.ultima_cota_vacinas = antigo.ultima_cota_vacinas;
    estado->estoque.obrigacoes_consultas = antigo.obrigacoes_consultas;
    estado->estoque.obrigacoes_vacinas = antigo.obrigacoes_vacinas;
    estado->estoque.ultima_obrigacao_consultas =
        antigo.ultima_obrigacao_consultas;
    estado->estoque.ultima_obrigacao_vacinas =
        antigo.ultima_obrigacao_vacinas;

    if (estado->estoque.ultimo_ciclo_repasse != 0u) {
        for (i = 0u; i < estado->estoque.quantidade_pendentes; ++i)
            estado->pendentes[i].reservado[0] =
                FLAG_RESERVA_CICLO_ANTERIOR;
    }
    if (reconstruir_reservas(estado) < 0 ||
        salvar_estado_municipal(caminho, estado) < 0)
        goto falha;
    return 0;

falha:
    {
        int erro = errno;
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        errno = erro;
    }
    return -1;
}

static int carregar_estado_municipal(const char *caminho,
                                     struct estado_municipal *estado)
{
    struct stat informacoes;
    int descritor;
    size_t bytes_registros;
    size_t bytes_pendentes;
    size_t tamanho_esperado;
    uint32_t primeiros[3];

    memset(estado, 0, sizeof(*estado));
    descritor = open(caminho, O_RDONLY);
    if (descritor < 0) {
        if (errno != ENOENT)
            return -1;
        estado->estoque.marca = MARCA_ESTOQUE;
        estado->estoque.versao = VERSAO_ESTOQUE;
        estado->estoque.estoque_disponivel[CONSULTA] = INITIAL_MUNICIPALITY_QUOTA;
        estado->estoque.estoque_disponivel[VACINA] = INITIAL_MUNICIPALITY_QUOTA;
        estado->estoque.proxima_sequencia = 1u;
        estado->estoque.proximo_id_registro = 1u;
        return salvar_estado_municipal(caminho, estado);
    }
    if (fstat(descritor, &informacoes) < 0) {
        int erro = errno;
        close(descritor);
        errno = erro;
        return -1;
    }

    if ((uintmax_t)informacoes.st_size == 3u * sizeof(uint32_t)) {
        if (ler_bytes(descritor, primeiros, sizeof(primeiros)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        close(descritor);
        if (primeiros[0] != MARCA_ESTOQUE_LEGADO) {
            errno = EINVAL;
            return -1;
        }
        estado->estoque.marca = MARCA_ESTOQUE;
        estado->estoque.versao = VERSAO_ESTOQUE;
        estado->estoque.estoque_disponivel[CONSULTA] = primeiros[1];
        estado->estoque.estoque_disponivel[VACINA] = primeiros[2];
        estado->estoque.proxima_sequencia = 1u;
        estado->estoque.proximo_id_registro = 1u;
        return salvar_estado_municipal(caminho, estado);
    }

    if ((uintmax_t)informacoes.st_size >= sizeof(struct estoque_municipal_v7)) {
        struct estoque_municipal_v7 antigo;
        if (lseek(descritor, 0, SEEK_SET) < 0 ||
            ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (antigo.marca == MARCA_ESTOQUE &&
            antigo.versao == VERSAO_ESTOQUE_V7) {
            int migrado = carregar_estado_municipal_v7(
                descritor, &informacoes, caminho, estado);
            int erro = errno;
            close(descritor);
            if (migrado < 0) {
                errno = erro;
                return -1;
            }
            return concluir_migracao_municipal(estado, migrado);
        }
    }

    if ((uintmax_t)informacoes.st_size >= sizeof(struct estoque_municipal_v6)) {
        struct estoque_municipal_v6 antigo;
        if (lseek(descritor, 0, SEEK_SET) < 0 ||
            ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (antigo.marca == MARCA_ESTOQUE &&
            antigo.versao == VERSAO_ESTOQUE_V6) {
            int migrado = carregar_estado_municipal_v6(
                descritor, &informacoes, caminho, estado);
            int erro = errno;
            close(descritor);
            if (migrado < 0) {
                errno = erro;
                return -1;
            }
            return concluir_migracao_municipal(estado, migrado);
        }
    }

    if ((uintmax_t)informacoes.st_size >= sizeof(struct estoque_municipal_v5)) {
        struct estoque_municipal_v5 antigo;
        if (lseek(descritor, 0, SEEK_SET) < 0 ||
            ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (antigo.marca == MARCA_ESTOQUE &&
            antigo.versao == VERSAO_ESTOQUE_V5) {
            int migrado = carregar_estado_municipal_v5(
                descritor, &informacoes, caminho, estado);
            int erro = errno;
            close(descritor);
            if (migrado < 0) {
                errno = erro;
                return -1;
            }
            return concluir_migracao_municipal(estado, migrado);
        }
    }

    if ((uintmax_t)informacoes.st_size >= sizeof(struct estoque_municipal_v2)) {
        struct estoque_municipal_v2 antigo;
        if (lseek(descritor, 0, SEEK_SET) < 0 ||
            ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (antigo.marca == MARCA_ESTOQUE &&
            antigo.versao == VERSAO_ESTOQUE_V2) {
            int migrado = carregar_estado_municipal_v2(
                descritor, &informacoes, caminho, estado);
            int erro = errno;
            close(descritor);
            errno = erro;
            return migrado;
        }
    }

    if ((uintmax_t)informacoes.st_size >= sizeof(struct estoque_municipal_v3)) {
        struct estoque_municipal_v3 antigo;
        if (lseek(descritor, 0, SEEK_SET) < 0 ||
            ler_bytes(descritor, &antigo, sizeof(antigo)) < 0) {
            int erro = errno;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (antigo.marca == MARCA_ESTOQUE &&
            antigo.versao == VERSAO_ESTOQUE_V3) {
            int migrado = carregar_estado_municipal_v3(
                descritor, &informacoes, caminho, estado);
            int erro = errno;
            close(descritor);
            if (migrado < 0) {
                errno = erro;
                return -1;
            }
            return concluir_migracao_municipal(estado, migrado);
        }
    }

    if ((uintmax_t)informacoes.st_size < sizeof(estado->estoque)) {
        close(descritor);
        errno = EINVAL;
        return -1;
    }
    if (lseek(descritor, 0, SEEK_SET) < 0 ||
        ler_bytes(descritor, &estado->estoque, sizeof(estado->estoque)) < 0) {
        int erro = errno;
        close(descritor);
        errno = erro;
        return -1;
    }
    if (estado->estoque.marca != MARCA_ESTOQUE ||
        estado->estoque.versao != VERSAO_ESTOQUE ||
        estado->estoque.proxima_sequencia == 0u ||
        estado->estoque.proxima_sequencia > MAX_SEQUENCIA_OPERACAO + 1u ||
        estado->estoque.proximo_id_registro == 0u ||
        estado->estoque.quantidade_pendentes > MAX_OPERACOES_PENDENTES ||
        estado->estoque.quantidade_registros > MAX_REGISTROS_SERVICO ||
        estado->estoque.estoque_disponivel[CONSULTA] < 0 ||
        estado->estoque.estoque_disponivel[VACINA] < 0 ||
        estado->estoque.estoque_reservado[CONSULTA] < 0 ||
        estado->estoque.estoque_reservado[VACINA] < 0) {
        close(descritor);
        errno = EINVAL;
        return -1;
    }
    bytes_registros = (size_t)estado->estoque.quantidade_registros *
                      sizeof(*estado->registros);
    bytes_pendentes = (size_t)estado->estoque.quantidade_pendentes *
                      sizeof(*estado->pendentes);
    if (bytes_registros > SIZE_MAX - sizeof(estado->estoque) ||
        bytes_pendentes > SIZE_MAX - sizeof(estado->estoque) - bytes_registros) {
        close(descritor);
        errno = EOVERFLOW;
        return -1;
    }
    tamanho_esperado = sizeof(estado->estoque) + bytes_registros + bytes_pendentes;
    if ((uintmax_t)informacoes.st_size != tamanho_esperado) {
        close(descritor);
        errno = EINVAL;
        return -1;
    }
    if (bytes_registros != 0u) {
        estado->registros = malloc(bytes_registros);
        if (estado->registros == NULL) {
            close(descritor);
            return -1;
        }
        if (ler_bytes(descritor, estado->registros, bytes_registros) < 0) {
            int erro = errno;
            free(estado->registros);
            estado->registros = NULL;
            close(descritor);
            errno = erro;
            return -1;
        }
    }
    if (bytes_pendentes != 0u) {
        estado->pendentes = malloc(bytes_pendentes);
        if (estado->pendentes == NULL) {
            int erro = errno;
            free(estado->registros);
            estado->registros = NULL;
            close(descritor);
            errno = erro;
            return -1;
        }
        if (ler_bytes(descritor, estado->pendentes, bytes_pendentes) < 0) {
            int erro = errno;
            free(estado->registros);
            free(estado->pendentes);
            estado->registros = NULL;
            estado->pendentes = NULL;
            close(descritor);
            errno = erro;
            return -1;
        }
    }
    if (close(descritor) < 0) {
        free(estado->registros);
        free(estado->pendentes);
        estado->registros = NULL;
        estado->pendentes = NULL;
        return -1;
    }
    {
        int64_t disponivel_anterior[SERVICE_COUNT];
        memcpy(disponivel_anterior, estado->estoque.estoque_disponivel,
               sizeof(disponivel_anterior));
        if (reconstruir_reservas(estado) < 0) {
            free(estado->registros);
            free(estado->pendentes);
            estado->registros = NULL;
            estado->pendentes = NULL;
            return -1;
        }
        if (memcmp(disponivel_anterior, estado->estoque.estoque_disponivel,
                   sizeof(disponivel_anterior)) != 0 &&
            salvar_estado_municipal(caminho, estado) < 0) {
            int erro = errno;
            free(estado->registros);
            free(estado->pendentes);
            estado->registros = NULL;
            estado->pendentes = NULL;
            errno = erro;
            return -1;
        }
    }
    return concluir_migracao_municipal(estado, 0);
}

static int validar_id_usuario(uint64_t id_usuario)
{
    uint8_t estado_origem = user_state_id(id_usuario);
    uint16_t municipio_origem = user_municipality_id(id_usuario);

    return datasus_municipality_local_index(estado_origem, municipio_origem, NULL);
}

static int persistir_atendimento(struct estado_municipal *estado,
                                 const char *caminho_estoque,
                                 uint16_t codigo_municipio,
                                 uint64_t id_usuario, enum servico servico,
                                 int64_t novo_offset)
{
    struct estoque_municipal estoque_anterior;
    struct registro_servico *registros_anteriores;
    struct registro_servico *novos_registros;
    struct operacao_pendente *pendentes_anteriores;
    struct operacao_pendente *novos_pendentes = NULL;
    struct registro_servico *registro;
    uint32_t *novo_indice = NULL;
    size_t nova_capacidade_indice = 0u;
    int64_t *contador;
    uint32_t id_operacao = 0u;
    int remoto;
    uint8_t estado_prestador;
    int resultado = -1;

    (void)pthread_mutex_lock(&mutex_estado_municipal);
    estoque_anterior = estado->estoque;
    registros_anteriores = estado->registros;
    pendentes_anteriores = estado->pendentes;
    contador = contador_servico(&estado->estoque, servico);
    if (!datasus_municipality_owner(codigo_municipio, &estado_prestador, NULL)) {
        errno = EINVAL;
        goto fim;
    }
    /* Toda solicitação recebe ID transacional persistente e confirmação
     * definitiva do Estado, inclusive quando a origem é o próprio Município.
     * O Estado reconhece esse caso e não cria dívida intraestadual artificial. */
    (void)estado_prestador;
    remoto = 1;

    if (*contador <= estado->estoque.estoque_reservado[(unsigned int)servico]) {
        resultado = 0;
        goto fim;
    }
    if (estado->estoque.quantidade_registros >= MAX_REGISTROS_SERVICO ||
        estado->estoque.proximo_id_registro == UINT64_MAX) {
        errno = ENOSPC;
        goto fim;
    }
    if (remoto) {
        uint64_t sequencia = estado->estoque.proxima_sequencia;
        if (sequencia > MAX_SEQUENCIA_OPERACAO ||
            estado->estoque.quantidade_pendentes >= MAX_OPERACOES_PENDENTES) {
            errno = sequencia > MAX_SEQUENCIA_OPERACAO ? ERANGE : ENOSPC;
            goto fim;
        }
        novos_pendentes = malloc(
            ((size_t)estado->estoque.quantidade_pendentes + 1u) *
            sizeof(*estado->pendentes));
        if (novos_pendentes == NULL)
            goto fim;
        if (estado->estoque.quantidade_pendentes != 0u)
            memcpy(novos_pendentes, estado->pendentes,
                   (size_t)estado->estoque.quantidade_pendentes *
                   sizeof(*estado->pendentes));
        if (datasus_transaction_id_make(codigo_municipio, (uint32_t)sequencia,
                                        &id_operacao) < 0) {
            free(novos_pendentes);
            novos_pendentes = NULL;
            goto fim;
        }
        {
            struct operacao_pendente *op =
                &novos_pendentes[estado->estoque.quantidade_pendentes];
            memset(op, 0, sizeof(*op));
            op->id_operacao = id_operacao;
            op->id_usuario = id_usuario;
            op->municipio_atendimento = codigo_municipio;
            op->servico = (uint8_t)servico;
        }
    }

    novos_registros = malloc(
        ((size_t)estado->estoque.quantidade_registros + 1u) *
        sizeof(*estado->registros));
    if (novos_registros == NULL) {
        free(novos_pendentes);
        goto fim;
    }
    if (estado->estoque.quantidade_registros != 0u)
        memcpy(novos_registros, estado->registros,
               (size_t)estado->estoque.quantidade_registros *
               sizeof(*estado->registros));
    registro = &novos_registros[estado->estoque.quantidade_registros];
    memset(registro, 0, sizeof(*registro));
    registro->id_registro = estado->estoque.proximo_id_registro;
    registro->id_operacao = id_operacao;
    registro->id_usuario = id_usuario;
    registro->instante_unix = (int64_t)time(NULL);
    registro->municipio_atendimento = codigo_municipio;
    registro->servico = (uint8_t)servico;
    registro->status = remoto ? REGISTRO_PENDENTE : REGISTRO_LOCAL;
    if (construir_indice_registros(novos_registros,
            estado->estoque.quantidade_registros + 1u,
            &novo_indice, &nova_capacidade_indice) < 0) {
        int erro = errno;
        free(novos_registros);
        free(novos_pendentes);
        errno = erro;
        goto fim;
    }

    estado->registros = novos_registros;
    ++estado->estoque.quantidade_registros;
    ++estado->estoque.proximo_id_registro;
    if (remoto) {
        estado->pendentes = novos_pendentes;
        ++estado->estoque.quantidade_pendentes;
        ++estado->estoque.proxima_sequencia;
    }

    if (remoto) {
        if (estado->estoque.estoque_reservado[(unsigned int)servico] == INT64_MAX) {
            errno = EOVERFLOW;
            estado->estoque = estoque_anterior;
            estado->registros = registros_anteriores;
            estado->pendentes = pendentes_anteriores;
            free(novos_registros);
            free(novos_pendentes);
            free(novo_indice);
            goto fim;
        }
        ++estado->estoque.estoque_reservado[(unsigned int)servico];
    } else {
        --(*contador);
    }
    estado->estoque.csv_offset = novo_offset;
    if (salvar_estado_municipal(caminho_estoque, estado) < 0) {
        int erro = errno;
        estado->estoque = estoque_anterior;
        estado->registros = registros_anteriores;
        estado->pendentes = pendentes_anteriores;
        (void)reconstruir_reservas(estado);
        free(novos_registros);
        free(novos_pendentes);
        free(novo_indice);
        /* Se rename já ocorreu, tenta restaurar o snapshot anterior. */
        (void)salvar_estado_municipal(caminho_estoque, estado);
        errno = erro;
        goto fim;
    }
    free(registros_anteriores);
    free(estado->indice_hash_registros);
    estado->indice_hash_registros = novo_indice;
    estado->capacidade_indice_registros = nova_capacidade_indice;
    if (remoto)
        free(pendentes_anteriores);

    printf("[Município %u] %s registrada para o usuário %" PRIu64
           "; saldo disponível: %" PRId64 "%s; registro local: %" PRIu64 ".\n",
           codigo_municipio, nome_servico(servico), id_usuario,
           *contador - estado->estoque.estoque_reservado[(unsigned int)servico],
           remoto ? "; reserva pendente" : "", registro->id_registro);
    fflush(stdout);
    resultado = 1;

fim:
    (void)pthread_mutex_unlock(&mutex_estado_municipal);
    return resultado;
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
    /* Códigos numéricos definidos na especificação: 0 = consulta; 1 = vacina.
     * Os nomes textuais permanecem aceitos como conveniência em massas antigas. */
    if (strcmp(limpo, "0") == 0 || strcmp(limpo, "consulta") == 0 ||
        strcmp(limpo, "consultas") == 0) {
        *servico = CONSULTA;
        return 0;
    }
    if (strcmp(limpo, "1") == 0 || strcmp(limpo, "vacina") == 0 ||
        strcmp(limpo, "vacinas") == 0) {
        *servico = VACINA;
        return 0;
    }
    return -1;
}

static int processar_linha_csv(struct estado_municipal *estado,
                               uint16_t codigo_municipio,
                               const char *caminho_estoque, char *linha,
                               unsigned long numero_linha, int64_t novo_offset)
{
    char *separador;
    char *texto_id;
    char *fim_id;
    char *texto_servico;
    unsigned long long id_convertido;
    enum servico servico;
    int resultado;

    texto_id = aparar_espacos(linha);
    if (*texto_id == '\0' || *texto_id == '#')
        return 0;
    separador = strchr(texto_id, ',');
    if (separador == NULL) {
        fprintf(stderr, "[Município %u] CSV linha %lu sem vírgula.\n",
                codigo_municipio, numero_linha);
        return 0;
    }
    *separador = '\0';
    texto_id = aparar_espacos(texto_id);
    texto_servico = aparar_espacos(separador + 1);
    if (strchr(texto_servico, ',') != NULL) {
        fprintf(stderr, "[Município %u] CSV linha %lu possui colunas extras.\n",
                codigo_municipio, numero_linha);
        return 0;
    }
    if (strcasecmp(texto_id, "user_id") == 0)
        return 0;

    errno = 0;
    id_convertido = strtoull(texto_id, &fim_id, 10);
    if (errno == ERANGE || texto_id[0] == '\0' || *fim_id != '\0' ||
        interpretar_servico(texto_servico, &servico) < 0 ||
        !validar_id_usuario((uint64_t)id_convertido)) {
        fprintf(stderr, "[Município %u] CSV linha %lu inválida.\n",
                codigo_municipio, numero_linha);
        return 0;
    }
    resultado = persistir_atendimento(estado, caminho_estoque,
                                     codigo_municipio,
                                     (uint64_t)id_convertido, servico,
                                     novo_offset);
    if (resultado == 0) {
        printf("[Município %u] %s indisponível para o usuário %" PRIu64
               ".\n", codigo_municipio, nome_servico(servico),
               (uint64_t)id_convertido);
        fflush(stdout);
        return 0;
    }
    return resultado;
}

static int atualizar_cursor_csv(struct estado_municipal *estado,
                                const char *caminho_estoque,
                                const struct stat *info,
                                int64_t novo_offset)
{
    struct estoque_municipal anterior;
    int resultado;
    (void)pthread_mutex_lock(&mutex_estado_municipal);
    anterior = estado->estoque;
    estado->estoque.csv_dispositivo = (uint64_t)info->st_dev;
    estado->estoque.csv_inode = (uint64_t)info->st_ino;
    estado->estoque.csv_offset = novo_offset;
    resultado = salvar_estado_municipal(caminho_estoque, estado);
    if (resultado < 0) {
        int erro = errno;
        estado->estoque = anterior;
        (void)salvar_estado_municipal(caminho_estoque, estado);
        errno = erro;
    }
    (void)pthread_mutex_unlock(&mutex_estado_municipal);
    return resultado;
}

static int consumir_csv(struct estado_municipal *estado,
                        uint8_t codigo_estado, uint16_t codigo_municipio,
                        const char *caminho_csv, const char *caminho_estoque)
{
    FILE *arquivo;
    struct stat info;
    char linha[TAMANHO_LINHA_CSV];
    unsigned long numero_linha = 0;
    int64_t offset;

    arquivo = fopen(caminho_csv, "r");
    if (arquivo == NULL)
        return errno == ENOENT ? 0 : -1;
    if (fstat(fileno(arquivo), &info) < 0) {
        int erro = errno;
        fclose(arquivo);
        errno = erro;
        return -1;
    }
    if (estado->estoque.csv_dispositivo != (uint64_t)info.st_dev ||
        estado->estoque.csv_inode != (uint64_t)info.st_ino ||
        info.st_size < estado->estoque.csv_offset) {
        if (atualizar_cursor_csv(estado, caminho_estoque, &info, 0) < 0) {
            int erro = errno;
            fclose(arquivo);
            errno = erro;
            return -1;
        }
    }
    offset = estado->estoque.csv_offset;
    if (fseeko(arquivo, (off_t)offset, SEEK_SET) < 0) {
        int erro = errno;
        fclose(arquivo);
        errno = erro;
        return -1;
    }

    while (fgets(linha, sizeof(linha), arquivo) != NULL) {
        size_t tamanho = strlen(linha);
        off_t proximo_offset;
        int linha_longa = 0;
        int linha_incompleta = 0;
        ++numero_linha;
        if (tamanho > 0u && linha[tamanho - 1u] != '\n') {
            int caractere = fgetc(arquivo);
            if (caractere == EOF) {
                linha_incompleta = 1;
            } else if (caractere != '\n') {
                linha_longa = 1;
                while (caractere != '\n' && caractere != EOF)
                    caractere = fgetc(arquivo);
                if (caractere == EOF)
                    linha_incompleta = 1;
            }
            if (ferror(arquivo)) {
                int erro = errno == 0 ? EIO : errno;
                fclose(arquivo);
                errno = erro;
                return -1;
            }
        }
        /* Uma linha sem terminador ainda pode estar sendo gravada. Não mova
         * o cursor nem a descarte: ela será relida quando o '\n' chegar. */
        if (linha_incompleta)
            break;
        proximo_offset = ftello(arquivo);
        if (proximo_offset < 0) {
            int erro = errno;
            fclose(arquivo);
            errno = erro;
            return -1;
        }
        if (linha_longa) {
            fprintf(stderr, "[Município %u] CSV linha %lu excede o limite.\n",
                    codigo_municipio, numero_linha);
            if (atualizar_cursor_csv(estado, caminho_estoque, &info,
                                     (int64_t)proximo_offset) < 0) {
                int erro = errno;
                fclose(arquivo);
                errno = erro;
                return -1;
            }
            continue;
        }
        if (processar_linha_csv(estado, codigo_municipio, caminho_estoque,
                                linha, numero_linha,
                                (int64_t)proximo_offset) < 0) {
            int erro = errno;
            fclose(arquivo);
            errno = erro;
            return -1;
        }
        /* A rotina de atendimento já salva o cursor junto com estoque/fila.
         * Cabeçalhos, linhas inválidas e estoque esgotado avançam separadamente. */
        if (estado->estoque.csv_offset != (int64_t)proximo_offset) {
            if (atualizar_cursor_csv(estado, caminho_estoque, &info,
                                     (int64_t)proximo_offset) < 0) {
                int erro = errno;
                fclose(arquivo);
                errno = erro;
                return -1;
            }
        }
    }
    if (ferror(arquivo)) {
        int erro = errno == 0 ? EIO : errno;
        fclose(arquivo);
        errno = erro;
        return -1;
    }
    if (fclose(arquivo) != 0)
        return -1;
    (void)codigo_estado;
    return 0;
}

static int sincronizar_pendentes(uint8_t codigo_estado,
                                 struct estado_municipal *estado,
                                 const char *caminho_estoque)
{
    for (;;) {
        struct operacao_pendente operacao;
        struct operacao_pendente *novos = NULL;
        struct operacao_pendente *anteriores;
        struct registro_servico *registro = NULL;
        uint32_t quantidade_anterior;
        uint8_t status_anterior;
        int status_rpc;
        int64_t *contador;
        int64_t contador_anterior;
        int64_t reservado_anterior;
        int concluida;
        struct datasus_municipality_stock estoque_transacao;

        (void)pthread_mutex_lock(&mutex_estado_municipal);
        if (estado->estoque.quantidade_pendentes == 0u) {
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            return 0;
        }
        operacao = estado->pendentes[0];
        (void)pthread_mutex_unlock(&mutex_estado_municipal);

        /* Reenvio idempotente: o Estado devolve o status já persistido. */
        status_rpc = rpc_register_operation(
            codigo_estado, "127.0.0.1", operacao.id_operacao,
            operacao.id_usuario, operacao.municipio_atendimento,
            operacao.servico);
        if (status_rpc < 0) {
            fprintf(stderr, "[Município %u] Estado indisponível via ONC RPC; "
                    "operação %" PRIu32 " mantida na fila.\n",
                    operacao.municipio_atendimento, operacao.id_operacao);
            return 0;
        }
        if (status_rpc == DATASUS_RPC_PENDING ||
            status_rpc == DATASUS_RPC_UNKNOWN) {
            status_rpc = rpc_query_operation(
                codigo_estado, "127.0.0.1", operacao.id_operacao,
                operacao.municipio_atendimento);
            if (status_rpc < 0 || status_rpc == DATASUS_RPC_PENDING ||
                status_rpc == DATASUS_RPC_UNKNOWN)
                return 0;
        }
        if (status_rpc != DATASUS_RPC_PROCESSED &&
            status_rpc != DATASUS_RPC_REJECTED) {
            errno = EPROTO;
            return -1;
        }

        (void)pthread_mutex_lock(&mutex_estado_municipal);
        if (estado->estoque.quantidade_pendentes == 0u ||
            estado->pendentes[0].id_operacao != operacao.id_operacao) {
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            continue;
        }
        registro = localizar_registro_servico(estado, operacao.id_operacao);
        if (registro == NULL || registro->status != REGISTRO_PENDENTE ||
            operacao.servico >= SERVICE_COUNT ||
            estado->estoque.estoque_reservado[operacao.servico] <= 0) {
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            errno = EINVAL;
            return -1;
        }
        contador = contador_servico(&estado->estoque,
                                    (enum servico)operacao.servico);
        concluida = status_rpc == DATASUS_RPC_PROCESSED;
        if (operacao.reservado[0] != 0u &&
            operacao.reservado[0] != FLAG_RESERVA_CICLO_ANTERIOR) {
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            errno = EINVAL;
            return -1;
        }
        estoque_transacao.available[operacao.servico] = *contador;
        estoque_transacao.reserved[operacao.servico] =
            estado->estoque.estoque_reservado[operacao.servico];
        if ((concluida
                ? datasus_municipality_commit(&estoque_transacao,
                    (enum servico)operacao.servico)
                : datasus_municipality_reject(&estoque_transacao,
                    (enum servico)operacao.servico,
                    operacao.reservado[0] == FLAG_RESERVA_CICLO_ANTERIOR)) < 0) {
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            errno = EPROTO;
            return -1;
        }
        if (estado->estoque.quantidade_pendentes > 1u) {
            novos = malloc(((size_t)estado->estoque.quantidade_pendentes - 1u) *
                           sizeof(*estado->pendentes));
            if (novos == NULL) {
                (void)pthread_mutex_unlock(&mutex_estado_municipal);
                return -1;
            }
            memcpy(novos, estado->pendentes + 1,
                   ((size_t)estado->estoque.quantidade_pendentes - 1u) *
                   sizeof(*estado->pendentes));
        }
        anteriores = estado->pendentes;
        quantidade_anterior = estado->estoque.quantidade_pendentes;
        status_anterior = registro->status;
        contador_anterior = *contador;
        reservado_anterior = estado->estoque.estoque_reservado[operacao.servico];
        registro->status = concluida ? REGISTRO_SINCRONIZADO : REGISTRO_REJEITADO;
        estado->pendentes = novos;
        --estado->estoque.quantidade_pendentes;
        *contador = estoque_transacao.available[operacao.servico];
        estado->estoque.estoque_reservado[operacao.servico] =
            estoque_transacao.reserved[operacao.servico];
        if (salvar_estado_municipal(caminho_estoque, estado) < 0) {
            int erro = errno;
            estado->pendentes = anteriores;
            estado->estoque.quantidade_pendentes = quantidade_anterior;
            estado->estoque.estoque_reservado[operacao.servico] = reservado_anterior;
            *contador = contador_anterior;
            registro->status = status_anterior;
            free(novos);
            (void)salvar_estado_municipal(caminho_estoque, estado);
            (void)pthread_mutex_unlock(&mutex_estado_municipal);
            errno = erro;
            return -1;
        }
        free(anteriores);
        (void)pthread_mutex_unlock(&mutex_estado_municipal);
        printf("[Município %u] operação %" PRIu32 " %s; saldo disponível: %" PRId64
               "; restam %" PRIu32 " pendente(s).\n",
               operacao.municipio_atendimento, operacao.id_operacao,
               concluida ? "confirmada" : "rejeitada", *contador,
               estado->estoque.quantidade_pendentes);
        fflush(stdout);
    }
}

static int aplicar_cota_municipal_rpc(uint64_t ciclo_id,
                                      uint16_t codigo_municipio,
                                      uint32_t consultas, uint32_t vacinas,
                                      uint32_t obrigacoes_consultas,
                                      uint32_t obrigacoes_vacinas)
{
    struct estoque_municipal anterior;
    uint8_t *marcadores_anteriores = NULL;
    uint32_t i;
    int resultado = -1;

    if (estado_rpc_municipal == NULL || ciclo_id == 0u ||
        codigo_municipio != codigo_rpc_municipio) {
        errno = EINVAL;
        return -1;
    }
    (void)pthread_mutex_lock(&mutex_estado_municipal);

    if (ciclo_id < estado_rpc_municipal->estoque.ultimo_ciclo_repasse) {
        errno = ESTALE;
        goto fim;
    }
    if (ciclo_id == estado_rpc_municipal->estoque.ultimo_ciclo_repasse) {
        if (consultas == estado_rpc_municipal->estoque.ultima_cota_consultas &&
            vacinas == estado_rpc_municipal->estoque.ultima_cota_vacinas &&
            obrigacoes_consultas == estado_rpc_municipal->estoque.ultima_obrigacao_consultas &&
            obrigacoes_vacinas == estado_rpc_municipal->estoque.ultima_obrigacao_vacinas) {
            resultado = 0; /* retransmissão idempotente do mesmo repasse */
        } else {
            errno = EPROTO; /* mesmo ciclo, conteúdo diferente */
        }
        goto fim;
    }

    anterior = estado_rpc_municipal->estoque;
    if (estado_rpc_municipal->estoque.quantidade_pendentes != 0u) {
        marcadores_anteriores = malloc(
            (size_t)estado_rpc_municipal->estoque.quantidade_pendentes);
        if (marcadores_anteriores == NULL)
            goto fim;
        for (i = 0u; i < estado_rpc_municipal->estoque.quantidade_pendentes; ++i)
            marcadores_anteriores[i] =
                estado_rpc_municipal->pendentes[i].reservado[0];
    }
    {
        struct datasus_municipality_stock estoque = {
            .available = {
                estado_rpc_municipal->estoque.estoque_disponivel[CONSULTA],
                estado_rpc_municipal->estoque.estoque_disponivel[VACINA]
            },
            .reserved = {
                estado_rpc_municipal->estoque.estoque_reservado[CONSULTA],
                estado_rpc_municipal->estoque.estoque_reservado[VACINA]
            }
        };
        const int64_t cotas_livres[SERVICE_COUNT] = {
            (int64_t)consultas, (int64_t)vacinas
        };
        if (datasus_municipality_apply_allocation(&estoque,
                                                 cotas_livres) < 0)
            goto fim;
        estado_rpc_municipal->estoque.estoque_disponivel[CONSULTA] =
            estoque.available[CONSULTA];
        estado_rpc_municipal->estoque.estoque_disponivel[VACINA] =
            estoque.available[VACINA];
    }
    /* Toda requisição já pendente no instante da alocação reservou unidade
     * da competência anterior. Marcar por registro permite distinguir uma
     * rejeição antiga (descarta a reserva antiga) de uma rejeição nova
     * (devolve a unidade à cota corrente). O byte reservado já integra o
     * registro persistido e não altera o tamanho do arquivo. */
    for (i = 0u; i < estado_rpc_municipal->estoque.quantidade_pendentes; ++i)
        estado_rpc_municipal->pendentes[i].reservado[0] =
            FLAG_RESERVA_CICLO_ANTERIOR;
    estado_rpc_municipal->estoque.ultimo_ciclo_repasse = ciclo_id;
    estado_rpc_municipal->estoque.ultima_cota_consultas = consultas;
    estado_rpc_municipal->estoque.ultima_cota_vacinas = vacinas;
    estado_rpc_municipal->estoque.obrigacoes_consultas = obrigacoes_consultas;
    estado_rpc_municipal->estoque.obrigacoes_vacinas = obrigacoes_vacinas;
    estado_rpc_municipal->estoque.ultima_obrigacao_consultas = obrigacoes_consultas;
    estado_rpc_municipal->estoque.ultima_obrigacao_vacinas = obrigacoes_vacinas;
    resultado = salvar_estado_municipal(caminho_rpc_estoque,
                                        estado_rpc_municipal);
    if (resultado < 0) {
        int erro = errno;
        estado_rpc_municipal->estoque = anterior;
        for (i = 0u; i < anterior.quantidade_pendentes; ++i)
            estado_rpc_municipal->pendentes[i].reservado[0] =
                marcadores_anteriores[i];
        (void)salvar_estado_municipal(caminho_rpc_estoque,
                                     estado_rpc_municipal);
        errno = erro;
    } else {
        printf("[RPC Estado] Município %u recebeu cota do ciclo %" PRIu64
               ": %" PRIu32 " consultas e %" PRIu32 " vacinas.\n",
               codigo_municipio, ciclo_id, consultas, vacinas);
        fflush(stdout);
    }

fim:
    free(marcadores_anteriores);
    (void)pthread_mutex_unlock(&mutex_estado_municipal);
    return resultado;
}

static int solicitar_encerramento_rpc(void)
{
    atomic_store_explicit(&encerrar_municipio_rpc, 1, memory_order_relaxed);
    return 0;
}

static int consumir_csv_protegido(struct estado_municipal *estado,
                                  uint8_t codigo_estado,
                                  uint16_t codigo_municipio,
                                  const char *caminho_csv,
                                  const char *caminho_estoque)
{
    return consumir_csv(estado, codigo_estado, codigo_municipio,
                        caminho_csv, caminho_estoque);
}

static int sincronizar_pendentes_protegido(uint8_t codigo_estado,
                                           struct estado_municipal *estado,
                                           const char *caminho_estoque)
{
    return sincronizar_pendentes(codigo_estado, estado, caminho_estoque);
}

int executar_municipio(int servidor_municipio, uint8_t codigo_estado,
                       uint16_t codigo_municipio, const char *caminho_csv,
                       const char *caminho_estoque)
{
    struct estado_municipal estado;
    int encerrar = 0;
    int rpc_ativo = 0;
    time_t proxima_tentativa_rpc = 0;

    if (carregar_estado_municipal(caminho_estoque, &estado) < 0) {
        perror("Não foi possível carregar o estado persistente do Município");
        return 1;
    }
    if (strlen(caminho_estoque) >= sizeof(caminho_rpc_estoque)) {
        free(estado.registros);
        free(estado.pendentes);
        free(estado.indice_hash_registros);
        errno = ENAMETOOLONG;
        return 1;
    }
    memcpy(caminho_rpc_estoque, caminho_estoque, strlen(caminho_estoque) + 1u);
    codigo_rpc_municipio = codigo_municipio;
    estado_rpc_municipal = &estado;
    atomic_store_explicit(&encerrar_municipio_rpc, 0, memory_order_relaxed);
    if (rpc_municipality_service_start(codigo_municipio,
                                       aplicar_cota_municipal_rpc,
                                       solicitar_encerramento_rpc) == 0) {
        rpc_ativo = 1;
    } else {
        perror("RPC do Município ainda indisponível; o atendimento local continuará e o registro será tentado novamente");
        proxima_tentativa_rpc = time(NULL) + 5;
    }

    if (consumir_csv_protegido(&estado, codigo_estado, codigo_municipio,
                               caminho_csv, caminho_estoque) < 0) {
        perror("Não foi possível consumir o CSV municipal");
        if (rpc_ativo)
            rpc_municipality_service_stop(codigo_municipio);
        estado_rpc_municipal = NULL;
        free(estado.registros);
        free(estado.pendentes);
        free(estado.indice_hash_registros);
        return 1;
    }
    if (estado.estoque.quantidade_pendentes > 0u) {
        printf("[Município %u] %" PRIu32
               " operação(ões) aguardam sincronização.\n",
               codigo_municipio, estado.estoque.quantidade_pendentes);
        fflush(stdout);
    }

    while (!encerrar &&
           atomic_load_explicit(&encerrar_municipio_rpc, memory_order_relaxed) == 0) {
        struct pollfd prontidao;
        int resultado_poll;
        prontidao.fd = servidor_municipio;
        prontidao.events = POLLIN;
        prontidao.revents = 0;
        resultado_poll = poll(&prontidao, 1u, 1000);
        if (resultado_poll < 0) {
            if (errno == EINTR)
                continue;
            perror("poll porta municipal");
            break;
        }
        if (resultado_poll == 0) {
            if (consumir_csv_protegido(&estado, codigo_estado, codigo_municipio,
                                       caminho_csv, caminho_estoque) < 0)
                perror("Falha ao verificar novas linhas do CSV municipal");
            if (!rpc_ativo && time(NULL) >= proxima_tentativa_rpc) {
                if (rpc_municipality_service_start(
                        codigo_municipio, aplicar_cota_municipal_rpc,
                        solicitar_encerramento_rpc) == 0) {
                    rpc_ativo = 1;
                    fprintf(stderr, "[Município %u] serviço ONC RPC registrado.\n",
                            codigo_municipio);
                } else {
                    proxima_tentativa_rpc = time(NULL) + 5;
                }
            }
            if (rpc_ativo)
                (void)sincronizar_pendentes_protegido(codigo_estado, &estado,
                                                     caminho_estoque);
            continue;
        }
        if ((prontidao.revents & (POLLERR | POLLNVAL)) != 0)
            break;
        if ((prontidao.revents & POLLIN) == 0)
            continue;

        {
            int descritor_estado = accept(servidor_municipio, NULL, NULL);
            int sessao_ativa = descritor_estado >= 0;
            if (descritor_estado < 0) {
                if (errno == EINTR)
                    continue;
                perror("accept Município–Estado");
                break;
            }
            if (rpc_ativo)
                (void)sincronizar_pendentes_protegido(codigo_estado, &estado,
                                                     caminho_estoque);
            while (sessao_ativa && !encerrar &&
                   atomic_load_explicit(&encerrar_municipio_rpc,
                                        memory_order_relaxed) == 0) {
                struct pollfd canal;
                int pronto;
                canal.fd = descritor_estado;
                canal.events = POLLIN;
                canal.revents = 0;
                pronto = poll(&canal, 1u, 1000);
                if (pronto < 0) {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                if (pronto == 0) {
                    if (consumir_csv_protegido(&estado, codigo_estado,
                                               codigo_municipio, caminho_csv,
                                               caminho_estoque) < 0)
                        perror("Falha ao verificar novas linhas do CSV municipal");
                    if (!rpc_ativo && time(NULL) >= proxima_tentativa_rpc) {
                        if (rpc_municipality_service_start(
                                codigo_municipio, aplicar_cota_municipal_rpc,
                                solicitar_encerramento_rpc) == 0) {
                            rpc_ativo = 1;
                            fprintf(stderr, "[Município %u] serviço ONC RPC registrado.\n",
                                    codigo_municipio);
                        } else {
                            proxima_tentativa_rpc = time(NULL) + 5;
                        }
                    }
                    if (rpc_ativo)
                        (void)sincronizar_pendentes_protegido(codigo_estado,
                                                             &estado,
                                                             caminho_estoque);
                    continue;
                }
                if ((canal.revents & (POLLHUP | POLLERR | POLLNVAL)) != 0)
                    break;
                if ((canal.revents & POLLIN) != 0) {
                    struct frame requisicao;
                    int recebido = recv_frame(descritor_estado, &requisicao);
                    if (recebido != 1) {
                        sessao_ativa = 0;
                        continue;
                    }
                    if (requisicao.type == MSG_STATE_SHUTDOWN) {
                        free_frame(&requisicao);
                        encerrar = 1;
                        sessao_ativa = 0;
                        continue;
                    }
                    /* O canal TCP legado fica restrito à supervisão da sessão.
                     * Atendimentos e cotas são trocados pelo serviço ONC RPC. */
                    free_frame(&requisicao);
                    sessao_ativa = 0;
                }
            }
            close(descritor_estado);
        }
    }
    if (rpc_ativo)
        rpc_municipality_service_stop(codigo_municipio);
    estado_rpc_municipal = NULL;
    free(estado.registros);
    free(estado.pendentes);
    free(estado.indice_hash_registros);
    return 0;
}
