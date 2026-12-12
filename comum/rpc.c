#include "rpc.h"
#include "mensagens_binarias.h"

#include <errno.h>
#include <rpc/rpc.h>
#include <rpc/pmap_clnt.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define RPC_TAMANHO_MAXIMO 64u
#define RPC_DATAGRAMA_MAXIMO (MAX_AUTH_BYTES + RPC_TAMANHO_MAXIMO + 64u)

struct mensagem_rpc {
    u_int tamanho;
    char corpo[RPC_TAMANHO_MAXIMO];
    u_int crc;
};

static SVCXPRT *servidor;
static uint32_t programa_servidor;
static atendimento_rpc atender_pedido;

/* Define a codificação binária usada para cada pedido ou resposta RPC. */
static bool_t xdr_mensagem(XDR *xdr, struct mensagem_rpc *mensagem) {
    return xdr_u_int(xdr, &mensagem->tamanho) && mensagem->tamanho <= RPC_TAMANHO_MAXIMO && xdr_opaque(xdr, mensagem->corpo, mensagem->tamanho) && xdr_u_int(xdr, &mensagem->crc);
}

/* XDR vazio usado em respostas que não precisam carregar dados. */
static bool_t xdr_vazio(XDR *xdr, void *dados) {
    (void)xdr;
    (void)dados;
    return 1;
}

/* Recebe uma chamada RPC, decodifica os dados e seleciona o atendimento. */
static void despachar(struct svc_req *pedido, SVCXPRT *transporte) {
    struct mensagem_rpc entrada = {0}, saida = {0};

    if (pedido->rq_proc == NULLPROC) {
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_vazio, NULL);
        return;
    }
    if (!svc_getargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada)) {
        svcerr_decode(transporte);
        return;
    }
    if (entrada.crc != calcular_crc32((uint8_t *)entrada.corpo, entrada.tamanho) || atender_pedido(pedido->rq_proc, (uint8_t *)entrada.corpo, entrada.tamanho, (uint8_t *)saida.corpo, &saida.tamanho) < 0 || saida.tamanho > RPC_TAMANHO_MAXIMO) {
        svcerr_systemerr(transporte);
    } else {
        saida.crc = calcular_crc32((uint8_t *)saida.corpo, saida.tamanho);
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_mensagem, (char *)&saida);
    }
    (void)svc_freeargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada);
}

/* Registra o programa RPC no processo local e prepara o descritor de atendimento. */
int rpc_iniciar(uint32_t programa, atendimento_rpc atender) {
    servidor = svcudp_create(RPC_ANYSOCK);
    if (servidor == NULL) {
        errno = EIO;
        return -1;
    }
    /* O registro e as chamadas usam a versão 1 do programa ONC RPC. */
    (void)pmap_unset(programa, 1u);
    if (!svc_register(servidor, programa, 1u, despachar, IPPROTO_UDP)) {
        svc_destroy(servidor);
        servidor = NULL;
        errno = ECONNREFUSED;
        return -1;
    }
    programa_servidor = programa;
    atender_pedido = atender;
    return 0;
}

/* Retorna o descritor que deve ser observado pelo poll do processo. */
int rpc_descritor(void) {
    return servidor == NULL ? -1 : servidor->xp_sock;
}

/* Retorna a porta RPC reservada ao processo atual. */
uint16_t rpc_porta(void) {
    return servidor == NULL ? 0u : servidor->xp_port;
}

/* Processa as chamadas RPC já prontas no descritor local. */
void rpc_atender(void) {
    svc_getreq_common(rpc_descritor());
}

/* Fecha cópias desnecessárias de descritores RPC em processos filhos. */
void rpc_fechar_copia(void) {
    if (servidor != NULL)
        svc_destroy(servidor);
    servidor = NULL;
}

/* Remove o registro RPC e libera os recursos do servidor. */
void rpc_encerrar(void) {
    if (servidor != NULL) {
        struct sockaddr_in endereco = {0};
        endereco.sin_family = AF_INET;
        endereco.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (pmap_getport(&endereco, programa_servidor, 1u, IPPROTO_UDP) == servidor->xp_port)
            svc_unregister(programa_servidor, 1u);
    }
    rpc_fechar_copia();
}

/* Executa uma chamada RPC síncrona com timeout em segundos. */
int rpc_chamar(uint32_t programa, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido, void *resposta, uint32_t tamanho_resposta, unsigned int segundos) {
    struct mensagem_rpc entrada = {0}, saida = {0};
    struct timeval limite = {(time_t)segundos, 0};
    CLIENT *cliente;
    enum clnt_stat resultado;

    if (tamanho_pedido > RPC_TAMANHO_MAXIMO || tamanho_resposta > RPC_TAMANHO_MAXIMO) {
        errno = EMSGSIZE;
        return -1;
    }
    entrada.tamanho = tamanho_pedido;
    memcpy(entrada.corpo, pedido, tamanho_pedido);
    entrada.crc = calcular_crc32((uint8_t *)entrada.corpo, entrada.tamanho);
    cliente = clnt_create("127.0.0.1", programa, 1u, "udp");
    if (cliente == NULL) {
        errno = ECONNREFUSED;
        return -1;
    }
    resultado = clnt_call(cliente, procedimento, (xdrproc_t)xdr_mensagem, (char *)&entrada, (xdrproc_t)xdr_mensagem, (char *)&saida, limite);
    clnt_destroy(cliente);
    if (resultado != RPC_SUCCESS || saida.tamanho != tamanho_resposta || saida.crc != calcular_crc32((uint8_t *)saida.corpo, saida.tamanho)) {
        errno = EPROTO;
        return -1;
    }
    memcpy(resposta, saida.corpo, tamanho_resposta);
    return 0;
}

/* Abre o canal local usado por um Município para conversar com seu Estado. */
int rpc_abrir_cliente(uint16_t porta) {
    struct sockaddr_in endereco = {.sin_family = AF_INET, .sin_port = htons(porta), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (porta == 0u) {
        errno = EINVAL;
        return -1;
    }
    int descritor = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (descritor < 0)
        return -1;
    if (connect(descritor, (const struct sockaddr *)&endereco, sizeof(endereco)) < 0) {
        int erro = errno;
        close(descritor);
        errno = erro;
        return -1;
    }
    return descritor;
}

/* Envia uma chamada assíncrona e associa-a ao identificador de transmição. */
int rpc_enviar(int descritor, uint32_t id_chamada, uint32_t programa, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido) {
    char datagrama[RPC_DATAGRAMA_MAXIMO];
    struct rpc_msg chamada = {0};
    struct mensagem_rpc entrada = {0};
    XDR xdr;

    if (tamanho_pedido > RPC_TAMANHO_MAXIMO) {
        errno = EMSGSIZE;
        return -1;
    }
    entrada.tamanho = tamanho_pedido;
    memcpy(entrada.corpo, pedido, tamanho_pedido);
    entrada.crc = calcular_crc32((uint8_t *)entrada.corpo, entrada.tamanho);
    chamada.rm_xid = id_chamada;
    chamada.rm_direction = CALL;
    chamada.rm_call.cb_rpcvers = RPC_MSG_VERSION;
    chamada.rm_call.cb_prog = programa;
    chamada.rm_call.cb_vers = 1u;
    chamada.rm_call.cb_proc = procedimento;
    chamada.rm_call.cb_cred = _null_auth;
    chamada.rm_call.cb_verf = _null_auth;
    xdrmem_create(&xdr, datagrama, sizeof(datagrama), XDR_ENCODE);
    int codificado = xdr_callmsg(&xdr, &chamada) && xdr_mensagem(&xdr, &entrada);
    u_int tamanho = xdr_getpos(&xdr);
    xdr_destroy(&xdr);
    if (!codificado) {
        errno = EPROTO;
        return -1;
    }
    return send(descritor, datagrama, tamanho, 0) < 0 ? -1 : 0;
}

/* Recebe uma resposta RPC e confere se ela pertence à chamada esperada. */
int rpc_receber(int descritor, uint32_t id_chamada, void *resposta, uint32_t tamanho_resposta) {
    uint8_t datagrama[RPC_DATAGRAMA_MAXIMO];
    char verificador[MAX_AUTH_BYTES];
    struct rpc_msg retorno = {0};
    struct mensagem_rpc saida = {0};
    XDR xdr;

    ssize_t tamanho = recv(descritor, datagrama, sizeof(datagrama), MSG_TRUNC);
    if (tamanho < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
    if ((size_t)tamanho < sizeof(uint32_t) || ler_u32(datagrama) != id_chamada)
        return 0;
    if ((size_t)tamanho > sizeof(datagrama)) {
        errno = EMSGSIZE;
        return -1;
    }
    retorno.acpted_rply.ar_verf.oa_base = verificador;
    retorno.acpted_rply.ar_results.where = (char *)&saida;
    retorno.acpted_rply.ar_results.proc = (xdrproc_t)xdr_mensagem;
    xdrmem_create(&xdr, (char *)datagrama, (u_int)tamanho, XDR_DECODE);
    int decodificado = xdr_replymsg(&xdr, &retorno) && xdr_getpos(&xdr) == (u_int)tamanho;
    xdr_destroy(&xdr);
    if (!decodificado || retorno.rm_reply.rp_stat != MSG_ACCEPTED || retorno.acpted_rply.ar_stat != SUCCESS || saida.tamanho != tamanho_resposta || saida.crc != calcular_crc32((uint8_t *)saida.corpo, saida.tamanho)) {
        errno = EPROTO;
        return -1;
    }
    memcpy(resposta, saida.corpo, tamanho_resposta);
    return 1;
}
