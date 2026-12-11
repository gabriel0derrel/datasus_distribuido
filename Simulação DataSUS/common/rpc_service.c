#include "rpc/rpc_service.h"
#include "rpc/datasus_rpc.h"
#include "common/model.h"
#include "common/protocol.h"

#include <errno.h>
#include <pthread.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <rpc/rpc.h>

#define DATASUS_STATE_PROGRAM_BASE UINT32_C(0x31234000)
#define DATASUS_MUNICIPALITY_PROGRAM_BASE UINT32_C(0x31235000)
#define RPC_TIMEOUT_SECONDS 5

extern int estado_registrar_rpc(uint32_t operation_id, uint64_t user_id,
                                uint16_t serving_municipality,
                                uint8_t service_type);
extern int estado_consultar_rpc(uint32_t operation_id,
                                uint16_t serving_municipality,
                                uint32_t *result_code);

static pthread_t servidor_thread;
static int servidor_ativo;
static atomic_int solicitar_parada_servidor;
static uint32_t programa_ativo;
static rpc_allocation_callback aplicar_cota;
static rpc_shutdown_callback solicitar_encerramento;
static uint16_t municipio_ativo;

static bool_t datasus_xdr_void(XDR *xdrs, ...)
{
    (void)xdrs;
    return TRUE;
}

static uint32_t crc_requisicao_atendimento(uint32_t operation_id,
                                          uint64_t user_id,
                                          uint16_t municipality_id,
                                          uint8_t service_type)
{
    uint8_t dados[15];
    write_u32(dados, operation_id);
    write_u64(dados + 4, user_id);
    write_u16(dados + 12, municipality_id);
    dados[14] = service_type;
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_requisicao_cota(uint64_t cycle_id,
                                    uint16_t municipality_id,
                                    uint32_t consultations,
                                    uint32_t vaccines,
                                    uint32_t pending_consultations,
                                    uint32_t pending_vaccines)
{
    uint8_t dados[26];
    write_u64(dados, cycle_id);
    write_u16(dados + 8, municipality_id);
    write_u32(dados + 10, consultations);
    write_u32(dados + 14, vaccines);
    write_u32(dados + 18, pending_consultations);
    write_u32(dados + 22, pending_vaccines);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_requisicao_encerramento(uint16_t municipality_id)
{
    uint8_t dados[2];
    write_u16(dados, municipality_id);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_resposta_encerramento(uint32_t accepted)
{
    uint8_t dados[4];
    write_u32(dados, accepted);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_resposta_transacao(uint32_t operation_id,
                                        uint32_t status,
                                        uint32_t result_code)
{
    uint8_t dados[12];
    write_u32(dados, operation_id);
    write_u32(dados + 4, status);
    write_u32(dados + 8, result_code);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_resposta_alocacao(uint64_t cycle_id,
                                       uint16_t municipality_id,
                                       uint32_t accepted)
{
    uint8_t dados[14];
    write_u64(dados, cycle_id);
    write_u16(dados + 8u, municipality_id);
    write_u32(dados + 10u, accepted);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_requisicao_situacao(uint16_t municipality_id,
                                        uint32_t operation_id)
{
    uint8_t dados[6];
    write_u16(dados, municipality_id);
    write_u32(dados + 2, operation_id);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static void despachar_rpc_estado(struct svc_req *requisicao,
                                 SVCXPRT *transporte)
{
    datasus_register_request pedido;
    datasus_status_request consulta;
    datasus_operation_response resposta;
    uint32_t status = DATASUS_RPC_UNKNOWN;
    uint32_t result_code = 0u;
    bool_t argumentos_lidos;

    memset(&pedido, 0, sizeof(pedido));
    memset(&consulta, 0, sizeof(consulta));
    memset(&resposta, 0, sizeof(resposta));
    if (requisicao->rq_proc == NULLPROC) {
        (void)svc_sendreply(transporte, (xdrproc_t)datasus_xdr_void, NULL);
        return;
    }
    if (requisicao->rq_proc == REGISTER_SERVICE) {
        argumentos_lidos = svc_getargs(
            transporte, (xdrproc_t)xdr_datasus_register_request,
            (caddr_t)&pedido);
        if (!argumentos_lidos) {
            svcerr_decode(transporte);
            return;
        }
        resposta.operation_id = pedido.operation_id;
        if (pedido.serving_municipality <= MAX_GLOBAL_MUNICIPALITY_ID &&
            datasus_municipality_global_id_valid((uint16_t)pedido.serving_municipality) &&
            pedido.service_type < SERVICE_COUNT &&
            pedido.crc32 == crc_requisicao_atendimento(
                (uint32_t)pedido.operation_id, (uint64_t)pedido.user_id,
                (uint16_t)pedido.serving_municipality,
                (uint8_t)pedido.service_type)) {
            int resultado = estado_registrar_rpc(
                (uint32_t)pedido.operation_id, (uint64_t)pedido.user_id,
                (uint16_t)pedido.serving_municipality,
                (uint8_t)pedido.service_type);
            if (resultado >= DATASUS_RPC_PENDING &&
                resultado <= DATASUS_RPC_REJECTED)
                status = (uint32_t)resultado;
        } else {
            status = DATASUS_RPC_REJECTED;
            result_code = (uint32_t)EINVAL;
        }
        if (!svc_sendreply(transporte,
                           (xdrproc_t)xdr_datasus_operation_response,
                           (caddr_t)&(datasus_operation_response){
                               resposta.operation_id, status, result_code,
                               crc_resposta_transacao(resposta.operation_id,
                                                      status, result_code)}))
            svcerr_systemerr(transporte);
        if (!svc_freeargs(transporte,
                          (xdrproc_t)xdr_datasus_register_request,
                          (caddr_t)&pedido))
            abort();
        return;
    }
    if (requisicao->rq_proc == QUERY_TRANSACTION) {
        argumentos_lidos = svc_getargs(
            transporte, (xdrproc_t)xdr_datasus_status_request,
            (caddr_t)&consulta);
        if (!argumentos_lidos) {
            svcerr_decode(transporte);
            return;
        }
        resposta.operation_id = consulta.operation_id;
        if (consulta.municipality_id <= MAX_GLOBAL_MUNICIPALITY_ID &&
            datasus_municipality_global_id_valid((uint16_t)consulta.municipality_id) &&
            consulta.crc32 == crc_requisicao_situacao(
                (uint16_t)consulta.municipality_id,
                (uint32_t)consulta.operation_id)) {
            int resultado = estado_consultar_rpc(
                (uint32_t)consulta.operation_id,
                (uint16_t)consulta.municipality_id, &result_code);
            if (resultado >= DATASUS_RPC_PENDING &&
                resultado <= DATASUS_RPC_REJECTED)
                status = (uint32_t)resultado;
        } else {
            status = DATASUS_RPC_REJECTED;
            result_code = (uint32_t)EINVAL;
        }
        resposta.status = status;
        resposta.result_code = result_code;
        resposta.crc32 = crc_resposta_transacao(resposta.operation_id,
                                                status, result_code);
        if (!svc_sendreply(transporte,
                           (xdrproc_t)xdr_datasus_operation_response,
                           (caddr_t)&resposta))
            svcerr_systemerr(transporte);
        if (!svc_freeargs(transporte,
                          (xdrproc_t)xdr_datasus_status_request,
                          (caddr_t)&consulta))
            abort();
        return;
    }
    svcerr_noproc(transporte);
}

static void despachar_rpc_municipio(struct svc_req *requisicao,
                                    SVCXPRT *transporte)
{
    datasus_allocation_request pedido;
    datasus_shutdown_request pedido_encerramento;
    datasus_register_response resposta;
    datasus_allocation_response resposta_alocacao;
    bool_t argumentos_lidos;

    memset(&pedido, 0, sizeof(pedido));
    memset(&resposta_alocacao, 0, sizeof(resposta_alocacao));
    resposta.accepted = 0;
    if (requisicao->rq_proc == NULLPROC) {
        (void)svc_sendreply(transporte, (xdrproc_t)datasus_xdr_void, NULL);
        return;
    }
    if (requisicao->rq_proc == SHUTDOWN_MUNICIPALITY) {
        memset(&pedido_encerramento, 0, sizeof(pedido_encerramento));
        if (!svc_getargs(transporte,
                         (xdrproc_t)xdr_datasus_shutdown_request,
                         (caddr_t)&pedido_encerramento)) {
            svcerr_decode(transporte);
            return;
        }
        if (pedido_encerramento.municipality_id == municipio_ativo &&
            pedido_encerramento.crc32 ==
                crc_requisicao_encerramento(municipio_ativo) &&
            solicitar_encerramento != NULL &&
            solicitar_encerramento() == 0)
            resposta.accepted = 1;
        resposta.crc32 = crc_resposta_encerramento(
            resposta.accepted != 0 ? 1u : 0u);
        if (!svc_sendreply(transporte,
                           (xdrproc_t)xdr_datasus_register_response,
                           (caddr_t)&resposta))
            svcerr_systemerr(transporte);
        if (!svc_freeargs(transporte,
                          (xdrproc_t)xdr_datasus_shutdown_request,
                          (caddr_t)&pedido_encerramento))
            abort();
        return;
    }
    if (requisicao->rq_proc != SET_ALLOCATION) {
        svcerr_noproc(transporte);
        return;
    }
    argumentos_lidos = svc_getargs(
        transporte, (xdrproc_t)xdr_datasus_allocation_request,
        (caddr_t)&pedido);
    if (!argumentos_lidos) {
        svcerr_decode(transporte);
        return;
    }

    resposta_alocacao.cycle_id = pedido.cycle_id;
    resposta_alocacao.municipality_id = pedido.municipality_id;
    if (pedido.cycle_id != 0u &&
        pedido.municipality_id == municipio_ativo &&
        pedido.municipality_id <= UINT16_MAX && aplicar_cota != NULL &&
        pedido.crc32 == crc_requisicao_cota(
            (uint64_t)pedido.cycle_id,
            (uint16_t)pedido.municipality_id,
            (uint32_t)pedido.consultations,
            (uint32_t)pedido.vaccines,
            (uint32_t)pedido.pending_consultations,
            (uint32_t)pedido.pending_vaccines) &&
        aplicar_cota((uint64_t)pedido.cycle_id,
                     (uint16_t)pedido.municipality_id,
                     (uint32_t)pedido.consultations,
                     (uint32_t)pedido.vaccines,
                     (uint32_t)pedido.pending_consultations,
                     (uint32_t)pedido.pending_vaccines) == 0)
        resposta_alocacao.accepted = 1;
    resposta_alocacao.crc32 = crc_resposta_alocacao(
        (uint64_t)resposta_alocacao.cycle_id,
        (uint16_t)resposta_alocacao.municipality_id,
        resposta_alocacao.accepted != 0 ? 1u : 0u);

    if (!svc_sendreply(transporte,
                       (xdrproc_t)xdr_datasus_allocation_response,
                       (caddr_t)&resposta_alocacao))
        svcerr_systemerr(transporte);
    if (!svc_freeargs(transporte,
                      (xdrproc_t)xdr_datasus_allocation_request,
                      (caddr_t)&pedido))
        abort();
}

static void *executar_servidor_rpc(void *argumento)
{
    struct pollfd *descritores_locais = NULL;
    int capacidade = 0;

    (void)argumento;

    /* svc_run() blocks indefinitely in poll() and does not give this program
     * a reliable cross-thread wake-up for a controlled shutdown.  Use the
     * documented svc_getreq_poll() interface with a bounded poll timeout.
     * A private descriptor array is required because libtirpc may grow its
     * global svc_pollfd array when it accepts additional RPC connections. */
    while (atomic_load_explicit(&solicitar_parada_servidor,
                                memory_order_relaxed) == 0) {
        struct pollfd *descritores_rpc = svc_pollfd;
        int quantidade = svc_max_pollfd;
        int indice;
        int prontos;

        if (descritores_rpc == NULL || quantidade <= 0) {
            struct timespec pausa = {0, 100000000L};
            (void)nanosleep(&pausa, NULL);
            continue;
        }

        if (quantidade > capacidade) {
            struct pollfd *novo = realloc(
                descritores_locais,
                (size_t)quantidade * sizeof(*descritores_locais));
            if (novo == NULL) {
                perror("Não foi possível alocar descritores RPC");
                break;
            }
            descritores_locais = novo;
            capacidade = quantidade;
        }

        for (indice = 0; indice < quantidade; ++indice) {
            descritores_locais[indice].fd = descritores_rpc[indice].fd;
            descritores_locais[indice].events = descritores_rpc[indice].events;
            descritores_locais[indice].revents = 0;
        }

        prontos = poll(descritores_locais, (nfds_t)quantidade, 100);
        if (prontos > 0) {
            /* The second argument is the number of ready descriptors returned
             * by poll(), not the total number of descriptors in the array. */
            svc_getreq_poll(descritores_locais, prontos);
        } else if (prontos < 0 && errno != EINTR) {
            perror("poll do servidor ONC RPC");
            break;
        }
    }

    free(descritores_locais);
    return NULL;
}

static int iniciar_servidor(uint32_t programa,
                            void (*despachante)(struct svc_req *, SVCXPRT *))
{
    if (servidor_ativo) {
        errno = EALREADY;
        return -1;
    }
    /* Um processo encerrado por SIGKILL não consegue remover sua entrada
     * antiga do rpcbind. O identificador do programa é exclusivo por Estado
     * ou Município; remove-se o mapeamento residual antes de registrar o novo
     * transporte durante a recuperação do processo. */
    svc_unreg(programa, 1u);
    if (svc_create(despachante, programa, 1u, "tcp") == 0) {
        errno = ENOSYS;
        return -1;
    }
    programa_ativo = programa;
    atomic_store_explicit(&solicitar_parada_servidor, 0, memory_order_relaxed);
    if (pthread_create(&servidor_thread, NULL, executar_servidor_rpc, NULL) != 0) {
        svc_unregister(programa, 1u);
        svc_exit();
        errno = EAGAIN;
        return -1;
    }
    servidor_ativo = 1;
    return 0;
}

static void parar_servidor(void)
{
    if (!servidor_ativo)
        return;
    atomic_store_explicit(&solicitar_parada_servidor, 1, memory_order_relaxed);
    (void)pthread_join(servidor_thread, NULL);
    svc_unregister(programa_ativo, 1u);
    servidor_ativo = 0;
    programa_ativo = 0u;
}

int rpc_service_start(uint8_t state_id)
{
    return iniciar_servidor(DATASUS_STATE_PROGRAM_BASE + (uint32_t)state_id,
                            despachar_rpc_estado);
}

void rpc_service_stop(uint8_t state_id)
{
    (void)state_id;
    parar_servidor();
}

int rpc_municipality_service_start(uint16_t municipality_id,
                                   rpc_allocation_callback allocation_callback,
                                   rpc_shutdown_callback shutdown_callback)
{
    if (!datasus_municipality_global_id_valid(municipality_id) || allocation_callback == NULL ||
        shutdown_callback == NULL) {
        errno = EINVAL;
        return -1;
    }
    municipio_ativo = municipality_id;
    aplicar_cota = allocation_callback;
    solicitar_encerramento = shutdown_callback;
    return iniciar_servidor(
        DATASUS_MUNICIPALITY_PROGRAM_BASE + (uint32_t)municipality_id,
        despachar_rpc_municipio);
}

void rpc_municipality_service_stop(uint16_t municipality_id)
{
    (void)municipality_id;
    parar_servidor();
    aplicar_cota = NULL;
    solicitar_encerramento = NULL;
    municipio_ativo = 0u;
}

static CLIENT *criar_cliente(const char *host, uint32_t programa)
{
    if (host == NULL || host[0] == '\0') {
        errno = EINVAL;
        return NULL;
    }
    return clnt_create(host, programa, 1u, "tcp");
}

static uint32_t crc_resposta_cliente(uint32_t operation_id,
                                      uint32_t status,
                                      uint32_t result_code)
{
    uint8_t dados[12];
    write_u32(dados, operation_id);
    write_u32(dados + 4, status);
    write_u32(dados + 8, result_code);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static uint32_t crc_consulta_cliente(uint16_t municipality_id,
                                     uint32_t operation_id)
{
    uint8_t dados[6];
    write_u16(dados, municipality_id);
    write_u32(dados + 2, operation_id);
    return protocol_crc32(dados, (uint32_t)sizeof(dados));
}

static int validar_resposta_operacao(const datasus_operation_response *resposta,
                                     uint32_t operation_id)
{
    if (resposta->operation_id != operation_id ||
        resposta->status > DATASUS_RPC_REJECTED ||
        resposta->crc32 != crc_resposta_cliente(
            operation_id, resposta->status, resposta->result_code)) {
        errno = EBADMSG;
        return -1;
    }
    return (int)resposta->status;
}

int rpc_register_operation(uint8_t state_id, const char *host,
                           uint32_t operation_id, uint64_t user_id,
                           uint16_t serving_municipality,
                           uint8_t service_type)
{
    datasus_register_request pedido;
    datasus_operation_response resposta;
    struct timeval limite = { RPC_TIMEOUT_SECONDS, 0 };
    CLIENT *cliente;
    enum clnt_stat status;
    uint32_t programa = DATASUS_STATE_PROGRAM_BASE + (uint32_t)state_id;
    int resultado;

    if (operation_id == 0u || !datasus_municipality_global_id_valid((uint16_t)serving_municipality) ||
        service_type >= SERVICE_COUNT) {
        errno = EINVAL;
        return -1;
    }
    cliente = criar_cliente(host, programa);
    if (cliente == NULL)
        return -1;
    memset(&pedido, 0, sizeof(pedido));
    memset(&resposta, 0, sizeof(resposta));
    pedido.operation_id = (u_int)operation_id;
    pedido.user_id = (u_quad_t)user_id;
    pedido.serving_municipality = (u_int)serving_municipality;
    pedido.service_type = (u_int)service_type;
    pedido.crc32 = crc_requisicao_atendimento(
        operation_id, user_id, serving_municipality, service_type);
    status = clnt_call(cliente, REGISTER_SERVICE,
                       (xdrproc_t)xdr_datasus_register_request,
                       (caddr_t)&pedido,
                       (xdrproc_t)xdr_datasus_operation_response,
                       (caddr_t)&resposta, limite);
    clnt_destroy(cliente);
    if (status != RPC_SUCCESS)
        return -1;
    resultado = validar_resposta_operacao(&resposta, operation_id);
    return resultado;
}

int rpc_query_operation(uint8_t state_id, const char *host,
                        uint32_t operation_id,
                        uint16_t serving_municipality)
{
    datasus_status_request pedido;
    datasus_operation_response resposta;
    struct timeval limite = { RPC_TIMEOUT_SECONDS, 0 };
    CLIENT *cliente;
    enum clnt_stat status;
    uint32_t programa = DATASUS_STATE_PROGRAM_BASE + (uint32_t)state_id;
    int resultado;

    if (operation_id == 0u || !datasus_municipality_global_id_valid((uint16_t)serving_municipality)) {
        errno = EINVAL;
        return -1;
    }
    cliente = criar_cliente(host, programa);
    if (cliente == NULL)
        return -1;
    memset(&pedido, 0, sizeof(pedido));
    memset(&resposta, 0, sizeof(resposta));
    pedido.municipality_id = serving_municipality;
    pedido.operation_id = operation_id;
    pedido.crc32 = crc_consulta_cliente(serving_municipality, operation_id);
    status = clnt_call(cliente, QUERY_TRANSACTION,
                       (xdrproc_t)xdr_datasus_status_request,
                       (caddr_t)&pedido,
                       (xdrproc_t)xdr_datasus_operation_response,
                       (caddr_t)&resposta, limite);
    clnt_destroy(cliente);
    if (status != RPC_SUCCESS)
        return -1;
    resultado = validar_resposta_operacao(&resposta, operation_id);
    return resultado;
}

int rpc_set_municipality_allocation(uint64_t cycle_id,
                                    uint16_t municipality_id,
                                    const char *host,
                                    uint32_t consultations,
                                    uint32_t vaccines,
                                    uint32_t pending_consultations,
                                    uint32_t pending_vaccines)
{
    datasus_allocation_request pedido;
    datasus_allocation_response resposta;
    struct timeval limite = { RPC_TIMEOUT_SECONDS, 0 };
    CLIENT *cliente;
    enum clnt_stat status;
    uint32_t programa;

    if (cycle_id == 0u || !datasus_municipality_global_id_valid(municipality_id)) {
        errno = EINVAL;
        return -1;
    }
    programa = DATASUS_MUNICIPALITY_PROGRAM_BASE + (uint32_t)municipality_id;
    cliente = criar_cliente(host, programa);
    if (cliente == NULL)
        return -1;

    memset(&pedido, 0, sizeof(pedido));
    memset(&resposta, 0, sizeof(resposta));
    pedido.cycle_id = (u_quad_t)cycle_id;
    pedido.municipality_id = (u_int)municipality_id;
    pedido.consultations = consultations;
    pedido.vaccines = vaccines;
    pedido.pending_consultations = pending_consultations;
    pedido.pending_vaccines = pending_vaccines;
    pedido.crc32 = crc_requisicao_cota(cycle_id, municipality_id,
                                       consultations, vaccines,
                                       pending_consultations, pending_vaccines);
    status = clnt_call(cliente, SET_ALLOCATION,
                       (xdrproc_t)xdr_datasus_allocation_request,
                       (caddr_t)&pedido,
                       (xdrproc_t)xdr_datasus_allocation_response,
                       (caddr_t)&resposta, limite);
    clnt_destroy(cliente);
    if (status != RPC_SUCCESS)
        return -1;
    if (resposta.cycle_id != (u_quad_t)cycle_id ||
        resposta.municipality_id != municipality_id ||
        (resposta.accepted != 0 && resposta.accepted != 1) ||
        resposta.crc32 != crc_resposta_alocacao(
            cycle_id, municipality_id, resposta.accepted != 0 ? 1u : 0u)) {
        errno = EBADMSG;
        return -1;
    }
    return resposta.accepted != 0 ? 1 : 0;
}

int rpc_municipality_is_alive(uint16_t municipality_id, const char *host)
{
    CLIENT *cliente;
    struct timeval limite = { RPC_TIMEOUT_SECONDS, 0 };
    enum clnt_stat status;
    if (!datasus_municipality_global_id_valid(municipality_id)) {
        errno = EINVAL;
        return -1;
    }
    cliente = criar_cliente(host, DATASUS_MUNICIPALITY_PROGRAM_BASE +
                                   (uint32_t)municipality_id);
    if (cliente == NULL)
        return 0;
    status = clnt_call(cliente, NULLPROC,
                       (xdrproc_t)datasus_xdr_void, NULL,
                       (xdrproc_t)datasus_xdr_void, NULL, limite);
    clnt_destroy(cliente);
    return status == RPC_SUCCESS ? 1 : 0;
}

int rpc_municipality_shutdown(uint16_t municipality_id, const char *host)
{
    datasus_shutdown_request pedido;
    datasus_register_response resposta;
    CLIENT *cliente;
    struct timeval limite = { RPC_TIMEOUT_SECONDS, 0 };
    enum clnt_stat status;
    if (!datasus_municipality_global_id_valid(municipality_id)) {
        errno = EINVAL;
        return -1;
    }
    cliente = criar_cliente(host, DATASUS_MUNICIPALITY_PROGRAM_BASE +
                                   (uint32_t)municipality_id);
    if (cliente == NULL)
        return -1;
    memset(&pedido, 0, sizeof(pedido));
    memset(&resposta, 0, sizeof(resposta));
    pedido.municipality_id = municipality_id;
    pedido.crc32 = crc_requisicao_encerramento(municipality_id);
    status = clnt_call(cliente, SHUTDOWN_MUNICIPALITY,
                       (xdrproc_t)xdr_datasus_shutdown_request,
                       (caddr_t)&pedido,
                       (xdrproc_t)xdr_datasus_register_response,
                       (caddr_t)&resposta, limite);
    clnt_destroy(cliente);
    if (status != RPC_SUCCESS)
        return -1;
    if ((resposta.accepted != 0 && resposta.accepted != 1) ||
        resposta.crc32 != crc_resposta_encerramento(
            resposta.accepted != 0 ? 1u : 0u)) {
        errno = EBADMSG;
        return -1;
    }
    return resposta.accepted != 0 ? 1 : 0;
}
