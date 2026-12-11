#define _POSIX_C_SOURCE 200809L
#include "rpc/datasus_rpc.h"
#include "common/model.h"
#include "common/domain.h"
#include "common/protocol.h"
#include "rpc/rpc_service.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <rpc/rpc.h>

#define PROG_STATE_BASE UINT32_C(0x31234000)

static int converter_id(const char *texto, unsigned long maximo,
                        unsigned long *valor)
{
    char *fim = NULL;
    unsigned long convertido;
    errno = 0;
    convertido = strtoul(texto, &fim, 10);
    if (errno != 0 || texto[0] == '\0' || fim == texto || *fim != '\0' ||
        convertido > maximo)
        return -1;
    *valor = convertido;
    return 0;
}

static uint8_t *ler_snapshot(const char *caminho, size_t *tamanho)
{
    FILE *arquivo = fopen(caminho, "rb");
    uint8_t *dados;
    long tamanho_arquivo;
    if (arquivo == NULL)
        return NULL;
    if (fseek(arquivo, 0, SEEK_END) != 0 ||
        (tamanho_arquivo = ftell(arquivo)) < 0 ||
        fseek(arquivo, 0, SEEK_SET) != 0) {
        fclose(arquivo);
        errno = EIO;
        return NULL;
    }
    dados = malloc((size_t)tamanho_arquivo == 0u ? 1u :
                   (size_t)tamanho_arquivo);
    if (dados == NULL) {
        fclose(arquivo);
        return NULL;
    }
    {
        size_t lidos = fread(dados, 1u, (size_t)tamanho_arquivo, arquivo);
        int erro_fechamento = fclose(arquivo);
        if (lidos != (size_t)tamanho_arquivo || erro_fechamento != 0) {
            free(dados);
            errno = EIO;
            return NULL;
        }
    }
    *tamanho = (size_t)tamanho_arquivo;
    return dados;
}

static uint32_t crc_status_request(uint16_t municipality, uint32_t operation)
{
    uint8_t bytes[6];
    write_u16(bytes, municipality);
    write_u32(bytes + 2u, operation);
    return protocol_crc32(bytes, (uint32_t)sizeof(bytes));
}

static uint32_t crc_operation_response(const datasus_operation_response *r)
{
    uint8_t bytes[12];
    write_u32(bytes, r->operation_id);
    write_u32(bytes + 4u, r->status);
    write_u32(bytes + 8u, r->result_code);
    return protocol_crc32(bytes, (uint32_t)sizeof(bytes));
}

static int consultar_status(uint8_t state_id, uint16_t municipality,
                            uint32_t operation, datasus_operation_response *r)
{
    datasus_status_request query;
    CLIENT *client;
    struct timeval timeout = {5, 0};
    enum clnt_stat status;
    memset(&query, 0, sizeof(query));
    memset(r, 0, sizeof(*r));
    query.municipality_id = municipality;
    query.operation_id = operation;
    query.crc32 = crc_status_request(municipality, operation);
    client = clnt_create("127.0.0.1", PROG_STATE_BASE + state_id, 1u, "tcp");
    if (client == NULL) {
        clnt_pcreateerror("RPC consulta de transação");
        return -1;
    }
    status = clnt_call(client, QUERY_TRANSACTION,
                       (xdrproc_t)xdr_datasus_status_request, (caddr_t)&query,
                       (xdrproc_t)xdr_datasus_operation_response, (caddr_t)r,
                       timeout);
    clnt_destroy(client);
    if (status != RPC_SUCCESS || r->operation_id != operation ||
        r->crc32 != crc_operation_response(r)) {
        fprintf(stderr, "Consulta de situação RPC inválida (status=%d).\n",
                (int)status);
        return -1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    unsigned long state_id;
    unsigned long municipality_id;
    unsigned int municipality_local;
    uint16_t municipality_origin;
    CLIENT *client;
    datasus_register_request request;
    datasus_operation_response response;
    struct timeval timeout = {5, 0};
    enum clnt_stat status;
    uint8_t canonical[15];
    uint8_t *after_first;
    uint8_t *after_second;
    size_t size_first;
    size_t size_second;
    uint32_t operation_id;
    uint64_t user_id;
    time_t deadline;

    if (argc != 4 || converter_id(argv[1], 31ul, &state_id) < 0 ||
        converter_id(argv[2], 319ul, &municipality_id) < 0) {
        fprintf(stderr,
                "Uso: %s ID_ESTADO ID_MUNICIPIO_GLOBAL CAMINHO_SNAPSHOT_ESTADUAL\n",
                argv[0]);
        return 2;
    }
    if (!datasus_municipality_local_index((unsigned int)state_id,
                                           (uint16_t)municipality_id,
                                           &municipality_local) ||
        MUNICIPALITIES_PER_STATE < 2u) {
        fprintf(stderr, "O Município prestador deve pertencer à configuração do Estado.\n");
        return 2;
    }
    municipality_origin = datasus_municipality_global_id(
        (unsigned int)state_id,
        municipality_local == 0u ? 1u : 0u);
    if (datasus_transaction_id_make((uint16_t)municipality_id, 1u,
                                    &operation_id) < 0)
        return 2;
    user_id = make_user_id(77u, (uint8_t)state_id,
                           municipality_origin);
    memset(&request, 0, sizeof(request));
    request.operation_id = (u_int)operation_id;
    request.user_id = (u_quad_t)user_id;
    request.serving_municipality = (u_int)municipality_id;
    request.service_type = CONSULTA;
    write_u32(canonical, operation_id);
    write_u64(canonical + 4u, user_id);
    write_u16(canonical + 12u, (uint16_t)municipality_id);
    canonical[14] = (uint8_t)CONSULTA;
    request.crc32 = protocol_crc32(canonical, (uint32_t)sizeof(canonical));

    client = clnt_create("127.0.0.1", PROG_STATE_BASE + (uint32_t)state_id,
                         1u, "tcp");
    if (client == NULL) {
        clnt_pcreateerror("RPC Estado");
        return 1;
    }
    memset(&response, 0, sizeof(response));
    status = clnt_call(client, REGISTER_SERVICE,
                       (xdrproc_t)xdr_datasus_register_request,
                       (caddr_t)&request,
                       (xdrproc_t)xdr_datasus_operation_response,
                       (caddr_t)&response, timeout);
    clnt_destroy(client);
    if (status != RPC_SUCCESS || response.operation_id != operation_id ||
        (response.status != DATASUS_RPC_PENDING &&
         response.status != DATASUS_RPC_PROCESSED) ||
        response.crc32 != crc_operation_response(&response)) {
        fprintf(stderr,
                "A resposta inicial não foi Pendente/Processada ou CRC inválido (RPC=%d, situação=%u).\n",
                (int)status, response.status);
        return 1;
    }

    /* O worker pode terminar logo após o ACK PENDENTE. Aguarda o resultado
     * definitivo usando a operação RPC separada de consulta de situação. */
    deadline = time(NULL) + 10;
    do {
        if (consultar_status((uint8_t)state_id, (uint16_t)municipality_id,
                             operation_id, &response) < 0)
            return 1;
        if (response.status == DATASUS_RPC_PROCESSED ||
            response.status == DATASUS_RPC_REJECTED)
            break;
        if (response.status != DATASUS_RPC_PENDING) {
            fprintf(stderr, "Estado inesperado para a transação: %u.\n",
                    response.status);
            return 1;
        }
        {
            struct timespec pause = {0, 100000000L};
            (void)nanosleep(&pause, NULL);
        }
    } while (time(NULL) < deadline);
    if (response.status != DATASUS_RPC_PROCESSED) {
        fprintf(stderr, "Transação não chegou ao estado Processada em 10 segundos.\n");
        return 1;
    }

    after_first = ler_snapshot(argv[3], &size_first);
    if (after_first == NULL) {
        perror("Leitura do snapshot após a primeira operação");
        return 1;
    }

    client = clnt_create("127.0.0.1", PROG_STATE_BASE + (uint32_t)state_id,
                         1u, "tcp");
    if (client == NULL) {
        free(after_first);
        clnt_pcreateerror("RPC Estado para repetição");
        return 1;
    }
    memset(&response, 0, sizeof(response));
    status = clnt_call(client, REGISTER_SERVICE,
                       (xdrproc_t)xdr_datasus_register_request,
                       (caddr_t)&request,
                       (xdrproc_t)xdr_datasus_operation_response,
                       (caddr_t)&response, timeout);
    clnt_destroy(client);
    if (status != RPC_SUCCESS || response.operation_id != operation_id ||
        response.status != DATASUS_RPC_PROCESSED ||
        response.crc32 != crc_operation_response(&response)) {
        fprintf(stderr,
                "Repetição idempotente não retornou o estado processado (RPC=%d, situação=%u).\n",
                (int)status, response.status);
        free(after_first);
        return 1;
    }

    after_second = ler_snapshot(argv[3], &size_second);
    if (after_second == NULL) {
        perror("Leitura do snapshot após a repetição");
        free(after_first);
        return 1;
    }
    if (size_first != size_second ||
        memcmp(after_first, after_second, size_first) != 0) {
        fprintf(stderr,
                "O snapshot estadual mudou após repetir a mesma operação; houve possível duplicação.\n");
        free(after_first);
        free(after_second);
        return 1;
    }
    free(after_first);
    free(after_second);
    puts("test_rpc_idempotency: OK (ACK pendente, consulta de situação, conclusão e repetição sem duplicação)");
    return 0;
}
