#include "rpc/datasus_rpc.h"
#include "common/protocol.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <rpc/rpc.h>

#define PROG_STATE_BASE UINT32_C(0x31234000)
#define PROG_MUNICIPALITY_BASE UINT32_C(0x31235000)

static uint32_t crc_resposta_operacao(const datasus_operation_response *r)
{
    uint8_t bytes[12];
    write_u32(bytes, (uint32_t)r->operation_id);
    write_u32(bytes + 4u, (uint32_t)r->status);
    write_u32(bytes + 8u, (uint32_t)r->result_code);
    return protocol_crc32(bytes, (uint32_t)sizeof(bytes));
}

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

int main(int argc, char **argv)
{
    unsigned long estado_id;
    unsigned long municipio_id;
    CLIENT *cliente_estado = NULL;
    CLIENT *cliente_municipio = NULL;
    datasus_register_request atendimento;
    datasus_allocation_request alocacao;
    datasus_shutdown_request encerramento;
    datasus_register_response resposta;
    datasus_operation_response resposta_operacao;
    datasus_allocation_response resposta_alocacao;
    struct timeval timeout = {5, 0};
    enum clnt_stat status;

    if (argc != 3 || converter_id(argv[1], 31ul, &estado_id) < 0 ||
        converter_id(argv[2], 8191ul, &municipio_id) < 0) {
        fprintf(stderr, "Uso: %s ID_ESTADO ID_MUNICIPIO_GLOBAL\n", argv[0]);
        return 2;
    }
    cliente_estado = clnt_create(
        "127.0.0.1", PROG_STATE_BASE + (uint32_t)estado_id, 1u, "tcp");
    if (cliente_estado == NULL) {
        clnt_pcreateerror("RPC Estado");
        return 1;
    }
    memset(&atendimento, 0, sizeof(atendimento));
    memset(&alocacao, 0, sizeof(alocacao));
    atendimento.operation_id = ((u_int)municipio_id << 19u) | 99u;
    atendimento.user_id = ((u_quad_t)1u << 18u) |
                          ((u_quad_t)estado_id << 13u) |
                          (u_quad_t)(municipio_id == 0ul ? 1ul :
                                     municipio_id - 1ul);
    atendimento.serving_municipality = (u_int)municipio_id;
    atendimento.service_type = 0u;
    atendimento.crc32 = 0u; /* deliberadamente inválido */
    memset(&resposta_operacao, 0, sizeof(resposta_operacao));
    status = clnt_call(cliente_estado, REGISTER_SERVICE,
                       (xdrproc_t)xdr_datasus_register_request,
                       (caddr_t)&atendimento,
                       (xdrproc_t)xdr_datasus_operation_response,
                       (caddr_t)&resposta_operacao, timeout);
    clnt_destroy(cliente_estado);
    if (status != RPC_SUCCESS ||
        resposta_operacao.operation_id != atendimento.operation_id ||
        resposta_operacao.status != 3u ||
        resposta_operacao.result_code != (uint32_t)EINVAL ||
        resposta_operacao.crc32 != crc_resposta_operacao(&resposta_operacao)) {
        fprintf(stderr, "RPC Estado não rejeitou CRC32 inválido (status=%d, state=%u).\n",
                (int)status, resposta_operacao.status);
        return 1;
    }

    cliente_municipio = clnt_create(
        "127.0.0.1", PROG_MUNICIPALITY_BASE + (uint32_t)municipio_id,
        1u, "tcp");
    if (cliente_municipio == NULL) {
        clnt_pcreateerror("RPC Município");
        return 1;
    }
    alocacao.cycle_id = (u_quad_t)1u;
    alocacao.municipality_id = (u_int)municipio_id;
    alocacao.consultations = 123u;
    alocacao.vaccines = 321u;
    alocacao.crc32 = 0u; /* deliberadamente inválido */
    memset(&resposta_alocacao, 0, sizeof(resposta_alocacao));
    status = clnt_call(cliente_municipio, SET_ALLOCATION,
                       (xdrproc_t)xdr_datasus_allocation_request,
                       (caddr_t)&alocacao,
                       (xdrproc_t)xdr_datasus_allocation_response,
                       (caddr_t)&resposta_alocacao, timeout);
    {
        uint8_t bytes[14];
        write_u64(bytes, (uint64_t)resposta_alocacao.cycle_id);
        write_u16(bytes + 8u, (uint16_t)resposta_alocacao.municipality_id);
        write_u32(bytes + 10u, resposta_alocacao.accepted != 0 ? 1u : 0u);
        if (status != RPC_SUCCESS ||
            resposta_alocacao.cycle_id != alocacao.cycle_id ||
            resposta_alocacao.municipality_id != alocacao.municipality_id ||
            resposta_alocacao.accepted != 0 ||
            resposta_alocacao.crc32 != protocol_crc32(bytes, sizeof(bytes))) {
            fprintf(stderr,
                    "RPC Município não rejeitou CRC32 inválido com resposta íntegra (status=%d, accepted=%d).\n",
                    (int)status, resposta_alocacao.accepted);
            clnt_destroy(cliente_municipio);
            return 1;
        }
    }

    memset(&encerramento, 0, sizeof(encerramento));
    encerramento.municipality_id = (u_int)municipio_id;
    encerramento.crc32 = 0u; /* deliberadamente inválido */
    resposta.accepted = 1;
    status = clnt_call(cliente_municipio, SHUTDOWN_MUNICIPALITY,
                       (xdrproc_t)xdr_datasus_shutdown_request,
                       (caddr_t)&encerramento,
                       (xdrproc_t)xdr_datasus_register_response,
                       (caddr_t)&resposta, timeout);
    clnt_destroy(cliente_municipio);
    {
        uint8_t bytes[4];
        write_u32(bytes, resposta.accepted != 0 ? 1u : 0u);
        if (status != RPC_SUCCESS || resposta.accepted != 0 ||
            resposta.crc32 != protocol_crc32(bytes, sizeof(bytes))) {
            fprintf(stderr,
                    "RPC de encerramento não rejeitou CRC32 inválido com resposta íntegra (status=%d, accepted=%d).\n",
                    (int)status, resposta.accepted);
            return 1;
        }
    }

    puts("test_rpc_bad_crc: OK (Estado, cotas municipais e encerramento rejeitaram CRC32 inválido)");
    return 0;
}
