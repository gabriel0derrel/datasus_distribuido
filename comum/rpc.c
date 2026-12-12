#include "rpc.h"
#include "mensagens_binarias.h"

#include <errno.h>
#include <pthread.h>
#include <rpc/rpc.h>
#include <rpc/pmap_clnt.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define RPC_TAMANHO_MAXIMO 64u

struct mensagem_rpc {
    u_int tamanho;
    char corpo[RPC_TAMANHO_MAXIMO];
    u_int crc;
};

struct cliente_rpc {
    CLIENT *transporte;
    int canal;
    struct timeval prazo;
    uint32_t programa;
    uint16_t porta;
};

struct pedido_rpc {
    uint32_t procedimento;
    struct mensagem_rpc mensagem;
};

struct resposta_rpc {
    int erro;
    struct mensagem_rpc mensagem;
};

static SVCXPRT *servidor;
static uint32_t programa_servidor;
static atendimento_rpc atender_pedido;

static bool_t xdr_mensagem(XDR *xdr, struct mensagem_rpc *mensagem) {
    // xdr converte tamanho, corpo e crc32
    return xdr_u_int(xdr, &mensagem->tamanho) && mensagem->tamanho <= RPC_TAMANHO_MAXIMO && xdr_opaque(xdr, mensagem->corpo, mensagem->tamanho) && xdr_u_int(xdr, &mensagem->crc);
}

static bool_t xdr_resposta_municipal(XDR *xdr, struct mensagem_rpc *mensagem) {
    char byte_extra;
    // A mensagem precisa ocupar todo o conteúdo restante do datagrama.
    return xdr_mensagem(xdr, mensagem) && !xdr_getbytes(xdr, &byte_extra, 1u);
}

static bool_t xdr_vazio(XDR *xdr, void *dados) {
    (void)xdr;
    (void)dados;
    return 1;
}

static void despachar(struct svc_req *pedido, SVCXPRT *transporte) {
    struct mensagem_rpc entrada = {0}, saida = {0};

    if (pedido->rq_proc == NULLPROC) { // consulta de disponibilidade
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_vazio, NULL);
        return;
    }
    if (!svc_getargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada)) {
        svcerr_decode(transporte);
        return;
    }
    // confere o crc32 de cada pedido antes do atendimento rpc
    if (entrada.crc != calcular_crc32((uint8_t *)entrada.corpo, entrada.tamanho) || atender_pedido(pedido->rq_proc, (uint8_t *)entrada.corpo, entrada.tamanho, (uint8_t *)saida.corpo, &saida.tamanho) < 0 || saida.tamanho > RPC_TAMANHO_MAXIMO) {
        svcerr_systemerr(transporte);
    } else {
        saida.crc = calcular_crc32((uint8_t *)saida.corpo, saida.tamanho); // acompanha a resposta rpc
        (void)svc_sendreply(transporte, (xdrproc_t)xdr_mensagem, (char *)&saida);
    }
    (void)svc_freeargs(transporte, (xdrproc_t)xdr_mensagem, (char *)&entrada);
}

int rpc_iniciar(uint32_t programa, atendimento_rpc atender) {
    servidor = svcudp_create(RPC_ANYSOCK); // escolhe porta udp livre
    if (servidor == NULL) {
        errno = EIO;
        return -1;
    }
    (void)pmap_unset(programa, 1u); // programa rpc na versão 1
    // registra no rpcbind a porta atribuída ao serviço
    if (!svc_register(servidor, programa, 1u, despachar, IPPROTO_UDP)) {
        svc_destroy(servidor);
        servidor = NULL;
        errno = ECONNREFUSED; // registro do serviço falhou
        return -1;
    }
    programa_servidor = programa;
    atender_pedido = atender; // define a rotina chamada por despachar
    return 0;
}

int rpc_descritor(void) {
    return servidor == NULL ? -1 : servidor->xp_sock;
}

uint16_t rpc_porta(void) {
    return servidor == NULL ? 0u : servidor->xp_port;
}

void rpc_atender(void) {
    svc_getreq_common(rpc_descritor());
}

void rpc_fechar_copia(void) {
    if (servidor != NULL)
        svc_destroy(servidor);
    servidor = NULL;
}

void rpc_encerrar(void) {
    if (servidor != NULL) {
        struct sockaddr_in endereco = {0};
        endereco.sin_family = AF_INET;
        endereco.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        // remove apenas o próprio registro
        if (pmap_getport(&endereco, programa_servidor, 1u, IPPROTO_UDP) == servidor->xp_port)
            svc_unregister(programa_servidor, 1u);
    }
    rpc_fechar_copia();
}

static int preparar_mensagem(struct mensagem_rpc *mensagem, const void *corpo, uint32_t tamanho) {
    if (tamanho > RPC_TAMANHO_MAXIMO) {
        errno = EMSGSIZE;
        return -1;
    }
    mensagem->tamanho = tamanho;
    if (tamanho > 0u)
        memcpy(mensagem->corpo, corpo, tamanho);
    mensagem->crc = calcular_crc32((const uint8_t *)mensagem->corpo, tamanho);
    return 0;
}

static int copiar_resposta(const struct mensagem_rpc *mensagem, void *corpo, uint32_t tamanho) {
    if (mensagem->tamanho != tamanho || mensagem->crc != calcular_crc32((const uint8_t *)mensagem->corpo, tamanho)) {
        errno = EPROTO;
        return -1;
    }
    if (tamanho > 0u)
        memcpy(corpo, mensagem->corpo, tamanho);
    return 0;
}

int rpc_chamar(uint32_t programa, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido, void *resposta, uint32_t tamanho_resposta, unsigned int segundos) {
    struct mensagem_rpc entrada = {0}, saida = {0};
    struct timeval limite = {(time_t)segundos, 0};
    CLIENT *cliente;
    enum clnt_stat resultado;

    if (tamanho_resposta > RPC_TAMANHO_MAXIMO) {
        errno = EMSGSIZE;
        return -1;
    }
    if (preparar_mensagem(&entrada, pedido, tamanho_pedido) < 0)
        return -1;
    cliente = clnt_create("127.0.0.1", programa, 1u, "udp"); // localiza a porta pelo programa rpc
    if (cliente == NULL) {
        errno = ECONNREFUSED;
        return -1;
    }
    // aguarda resposta com prazo
    resultado = clnt_call(cliente, procedimento, (xdrproc_t)xdr_mensagem, (char *)&entrada, (xdrproc_t)xdr_mensagem, (char *)&saida, limite);
    clnt_destroy(cliente);
    if (resultado != RPC_SUCCESS) {
        errno = EPROTO;
        return -1;
    }
    return copiar_resposta(&saida, resposta, tamanho_resposta);
}

static CLIENT *abrir_transporte_udp(uint32_t programa, uint16_t porta, struct timeval prazo) {
    struct sockaddr_in endereco = {.sin_family = AF_INET, .sin_port = htons(porta), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    struct timeval reenvio = {prazo.tv_sec + 1, 0};
    int socket_udp = RPC_ANYSOCK, conectar = 1;

    // O laço municipal controla o reenvio após o prazo da chamada.
    CLIENT *transporte = clntudp_create(&endereco, programa, 1u, reenvio, &socket_udp);
    if (transporte == NULL) {
        errno = ECONNREFUSED;
        return NULL;
    }
    if (!clnt_control(transporte, CLSET_CONNECT, &conectar)) {
        clnt_destroy(transporte);
        errno = EIO;
        return NULL;
    }
    return transporte;
}

static void *processar_chamadas(void *argumento) {
    struct cliente_rpc *cliente = argumento;
    struct pedido_rpc pedido;
    ssize_t lidos;

    for (;;) {
        do {
            lidos = recv(cliente->canal, &pedido, sizeof(pedido), 0);
        } while (lidos < 0 && errno == EINTR);
        if (lidos != (ssize_t)sizeof(pedido))
            break;

        struct resposta_rpc resposta = {0};
        if (cliente->transporte == NULL)
            cliente->transporte = abrir_transporte_udp(cliente->programa, cliente->porta, cliente->prazo);
        if (cliente->transporte == NULL) {
            resposta.erro = errno;
        } else {
            enum clnt_stat resultado = clnt_call(cliente->transporte, pedido.procedimento,
                (xdrproc_t)xdr_mensagem, &pedido.mensagem,
                (xdrproc_t)xdr_resposta_municipal, &resposta.mensagem, cliente->prazo);
            if (resultado != RPC_SUCCESS) {
                resposta.erro = resultado == RPC_TIMEDOUT ? ETIMEDOUT : EPROTO;
                // Mantém a porta antiga ocupada até abrir a nova e isola respostas atrasadas.
                CLIENT *novo = abrir_transporte_udp(cliente->programa, cliente->porta, cliente->prazo);
                clnt_destroy(cliente->transporte);
                cliente->transporte = novo;
            }
        }
        ssize_t escritos;
        do {
            escritos = send(cliente->canal, &resposta, sizeof(resposta), MSG_NOSIGNAL);
        } while (escritos < 0 && errno == EINTR);
        if (escritos != (ssize_t)sizeof(resposta))
            break;
    }
    if (cliente->transporte != NULL)
        clnt_destroy(cliente->transporte);
    close(cliente->canal);
    free(cliente);
    return NULL;
}

int rpc_abrir_cliente(uint32_t programa, uint16_t porta, unsigned int segundos) {
    struct timeval prazo = {(time_t)segundos, 0};
    int canais[2];
    pthread_attr_t atributos;
    pthread_t thread;

    if (porta == 0u || segundos == 0u) {
        errno = EINVAL;
        return -1;
    }
    struct cliente_rpc *cliente = malloc(sizeof(*cliente));
    if (cliente == NULL)
        return -1;
    CLIENT *transporte = abrir_transporte_udp(programa, porta, prazo);
    if (transporte == NULL) {
        int erro = errno;
        free(cliente);
        errno = erro;
        return -1;
    }
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, canais) < 0) {
        int erro = errno;
        clnt_destroy(transporte);
        free(cliente);
        errno = erro;
        return -1;
    }
    *cliente = (struct cliente_rpc){transporte, canais[1], prazo, programa, porta};

    // A thread libera seus recursos ao detectar o fechamento do canal.
    int erro = pthread_attr_init(&atributos);
    if (erro == 0) {
        erro = pthread_attr_setdetachstate(&atributos, PTHREAD_CREATE_DETACHED);
        if (erro == 0)
            erro = pthread_create(&thread, &atributos, processar_chamadas, cliente);
        pthread_attr_destroy(&atributos);
    }
    if (erro != 0) {
        close(canais[0]);
        close(canais[1]);
        clnt_destroy(transporte);
        free(cliente);
        errno = erro;
        return -1;
    }
    return canais[0];
}

int rpc_enviar(int descritor, uint32_t procedimento, const void *pedido, uint32_t tamanho_pedido) {
    struct pedido_rpc chamada = {.procedimento = procedimento};
    if (preparar_mensagem(&chamada.mensagem, pedido, tamanho_pedido) < 0)
        return -1;
    return send(descritor, &chamada, sizeof(chamada), MSG_DONTWAIT | MSG_NOSIGNAL) < 0 ? -1 : 0;
}

int rpc_receber(int descritor, void *resposta, uint32_t tamanho_resposta) {
    struct resposta_rpc retorno;
    ssize_t lidos = recv(descritor, &retorno, sizeof(retorno), MSG_DONTWAIT);
    if (lidos < 0)
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : -1;
    if (lidos != (ssize_t)sizeof(retorno)) {
        errno = EPROTO;
        return -1;
    }
    if (retorno.erro != 0) {
        errno = retorno.erro;
        return -1;
    }
    return copiar_resposta(&retorno.mensagem, resposta, tamanho_resposta) < 0 ? -1 : 1;
}
