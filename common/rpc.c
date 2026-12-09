#include "rpc.h"
#include "protocol.h"

#include <errno.h>
#include <rpc/rpc.h>
#include <rpc/pmap_clnt.h>
#include <string.h>

#define RPC_VERSAO 1u
#define RPC_TAMANHO_MAXIMO 64u

struct mensagem_rpc {
    u_int tamanho;
    char corpo[RPC_TAMANHO_MAXIMO];
    u_int crc;
};

static SVCXPRT *servidor;
static uint32_t programa_servidor;
static atendimento_rpc atender_pedido;

static bool_t xdr_mensagem(XDR *xdr, struct mensagem_rpc *mensagem)
{
    return xdr_u_int(xdr, &mensagem->tamanho) &&
           mensagem->tamanho <= RPC_TAMANHO_MAXIMO &&
           xdr_opaque(xdr, mensagem->corpo, mensagem->tamanho) &&
           xdr_u_int(xdr, &mensagem->crc);
}

static bool_t xdr_vazio(XDR *xdr, void *dados)
{
    (void)xdr;
    (void)dados;
    return TRUE;
}

static void despachar(struct svc_req *pedido, SVCXPRT *transporte)
{
    struct mensagem_rpc entrada = {0}, saida = {0};

    if (pedido->rq_proc == NULLPROC) {
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_vazio, NULL);
        return;
    }
    if (!svc_getargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada)) {
        svcerr_decode(transporte);
        return;
    }
    if (entrada.crc != calcular_crc32((uint8_t *)entrada.corpo,
                                     entrada.tamanho) ||
        atender_pedido(pedido->rq_proc, (uint8_t *)entrada.corpo,
                       entrada.tamanho, (uint8_t *)saida.corpo,
                       &saida.tamanho) < 0 ||
        saida.tamanho > RPC_TAMANHO_MAXIMO) {
        svcerr_systemerr(transporte);
    } else {
        saida.crc = calcular_crc32((uint8_t *)saida.corpo, saida.tamanho);
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_mensagem,
                           (char *)&saida);
    }
    (void)svc_freeargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada);
}

int rpc_iniciar(uint32_t programa, atendimento_rpc atender)
{
    servidor = svcudp_create(RPC_ANYSOCK);
    if (servidor == NULL) {
        errno = EIO;
        return -1;
    }
    (void)pmap_unset(programa, RPC_VERSAO);
    if (!svc_register(servidor, programa, RPC_VERSAO, despachar, IPPROTO_UDP)) {
        svc_destroy(servidor);
        servidor = NULL;
        errno = ECONNREFUSED;
        return -1;
    }
    programa_servidor = programa;
    atender_pedido = atender;
    return 0;
}

int rpc_descritor(void)
{
    return servidor == NULL ? -1 : servidor->xp_sock;
}

void rpc_atender(void)
{
    fd_set prontos;
    FD_ZERO(&prontos);
    FD_SET(rpc_descritor(), &prontos);
    svc_getreqset(&prontos);
}

void rpc_fechar_copia(void)
{
    if (servidor != NULL)
        svc_destroy(servidor);
    servidor = NULL;
}

void rpc_encerrar(void)
{
    if (servidor != NULL) {
        struct sockaddr_in endereco = {0};
        endereco.sin_family = AF_INET;
        endereco.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (pmap_getport(&endereco, programa_servidor, RPC_VERSAO, IPPROTO_UDP) ==
            servidor->xp_port)
            svc_unregister(programa_servidor, RPC_VERSAO);
    }
    rpc_fechar_copia();
}

int rpc_chamar(uint32_t programa, uint32_t procedimento,
               const void *pedido, uint32_t tamanho_pedido,
               void *resposta, uint32_t tamanho_resposta, unsigned int segundos)
{
    struct mensagem_rpc entrada = {0}, saida = {0};
    struct timeval limite = {(time_t)segundos, 0};
    CLIENT *cliente;
    enum clnt_stat resultado;

    if (tamanho_pedido > RPC_TAMANHO_MAXIMO ||
        tamanho_resposta > RPC_TAMANHO_MAXIMO) {
        errno = EMSGSIZE;
        return -1;
    }
    entrada.tamanho = tamanho_pedido;
    memcpy(entrada.corpo, pedido, tamanho_pedido);
    entrada.crc = calcular_crc32((uint8_t *)entrada.corpo, entrada.tamanho);
    cliente = clnt_create("127.0.0.1", programa, RPC_VERSAO, "udp");
    if (cliente == NULL) {
        errno = ECONNREFUSED;
        return -1;
    }
    resultado = clnt_call(cliente, procedimento,
                          (xdrproc_t)xdr_mensagem, (char *)&entrada,
                          (xdrproc_t)xdr_mensagem, (char *)&saida, limite);
    clnt_destroy(cliente);
    if (resultado != RPC_SUCCESS || saida.tamanho != tamanho_resposta ||
        saida.crc != calcular_crc32((uint8_t *)saida.corpo, saida.tamanho)) {
        errno = EPROTO;
        return -1;
    }
    memcpy(resposta, saida.corpo, tamanho_resposta);
    return 0;
}
