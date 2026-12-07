#include "model.h"
#include "municipio.h"
#include "persistence.h"
#include "protocol.h"
#include "network.h"

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORTA_ESTADO_BASE 1800u
#define PORTA_MUNICIPIO_BASE 20000u
#define TAMANHO_ENDERECO 256u
#define TEMPO_ESPERA_REDE 60
#define MARCA_COMPENSACOES UINT32_C(0x434d5031)
#define VERSAO_COMPENSACOES 1u

struct compensacoes_municipais {
    uint32_t marca;
    uint32_t versao;
    int64_t saldo_interno[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    uint64_t credito_externo[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
};

struct dados_estado {
    uint8_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
    char caminho_dividas[PATH_MAX];
    char caminho_compensacoes[PATH_MAX];
};

struct corte_mensal {
    int valido;
    uint8_t dividas[DEBT_TABLE_SIZE];
    struct compensacoes_municipais compensacoes;
};

struct municipio_local {
    int descritor;
    pid_t pid;
};

struct evento_descritor {
    int type;
    unsigned int indice;
};

enum tipo_evento {
    EVENTO_FEDERACAO = 1,
    EVENTO_MUNICIPIO = 2,
    EVENTO_SERVIDOR = 3
};

static volatile sig_atomic_t continuar_executando = 1;

static void sinalizar_encerramento(int sinal)
{
    (void)sinal;
    continuar_executando = 0;
}

static int converter_uint(const char *texto, unsigned long maximo,
                          unsigned long *valor)
{
    char *fim;
    unsigned long convertido;

    errno = 0;
    convertido = strtoul(texto, &fim, 10);
    if (errno != 0 || texto[0] == '\0' || *fim != '\0' ||
        convertido > maximo)
        return -1;
    *valor = convertido;
    return 0;
}

static void uso(const char *programa)
{
    fprintf(stderr,
            "Uso: %s --id ID --federacao HOST:PORTA [opções]\n"
            "  --port PORTA          porta TCP deste Estado "
            "(padrão: 1800 + ID)\n"
            "  --bind ENDERECO       endereço local (padrão: 0.0.0.0)\n"
            "  --anunciar ENDERECO   endereço informado à Federação "
            "(padrão: 127.0.0.1)\n"
            "  --data-dir DIRETORIO  persistência (padrão: data)\n"
            "  --csv-dir DIRETORIO   CSVs de entrada (padrão: data/csv)\n",
            programa);
}

static int salvar_dividas(const struct dados_estado *dados)
{
    return save_file_atomic(dados->caminho_dividas, dados->dividas,
                                  sizeof(dados->dividas));
}

static int salvar_compensacoes(const struct dados_estado *dados)
{
    return save_file_atomic(dados->caminho_compensacoes,
                                  &dados->compensacoes,
                                  sizeof(dados->compensacoes));
}

static int carregar_dados_estado(struct dados_estado *dados,
                                 const char *diretorio_dados,
                                 uint8_t codigo_estado)
{
    char diretorio_estado[PATH_MAX];
    int resultado;

    if (snprintf(diretorio_estado, sizeof(diretorio_estado), "%s/estado_%u",
                 diretorio_dados, (unsigned int)codigo_estado) >=
        (int)sizeof(diretorio_estado) ||
        snprintf(dados->caminho_dividas, sizeof(dados->caminho_dividas),
                 "%s/dividas_interestaduais.bin", diretorio_estado) >=
        (int)sizeof(dados->caminho_dividas) ||
        snprintf(dados->caminho_compensacoes,
                 sizeof(dados->caminho_compensacoes),
                 "%s/compensacoes_municipais.bin", diretorio_estado) >=
        (int)sizeof(dados->caminho_compensacoes)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (ensure_directory(diretorio_estado) < 0)
        return -1;

    memset(dados->dividas, 0, sizeof(dados->dividas));
    resultado = load_file_exact(dados->caminho_dividas, dados->dividas,
                                       sizeof(dados->dividas));
    if (resultado < 0)
        return -1;
    if (resultado == 0 && salvar_dividas(dados) < 0)
        return -1;

    memset(&dados->compensacoes, 0, sizeof(dados->compensacoes));
    resultado = load_file_exact(dados->caminho_compensacoes,
                                       &dados->compensacoes,
                                       sizeof(dados->compensacoes));
    if (resultado < 0)
        return -1;
    if (resultado == 0) {
        dados->compensacoes.marca = MARCA_COMPENSACOES;
        dados->compensacoes.versao = VERSAO_COMPENSACOES;
        if (salvar_compensacoes(dados) < 0)
            return -1;
    } else if (dados->compensacoes.marca != MARCA_COMPENSACOES ||
               dados->compensacoes.versao != VERSAO_COMPENSACOES) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int registrar_na_federacao(const char *endereco_federacao,
                                  uint16_t porta_federacao,
                                  const char *endereco_anunciado,
                                  uint8_t codigo_estado, uint16_t porta_estado)
{
    uint8_t corpo[4u + TAMANHO_ENDERECO];
    size_t tamanho_endereco = strlen(endereco_anunciado);
    struct timeval limite;
    struct frame resposta;
    int descritor;
    int recebido;

    if (tamanho_endereco == 0u || tamanho_endereco >= TAMANHO_ENDERECO) {
        errno = ENAMETOOLONG;
        return -1;
    }
    descritor = tcp_connect(endereco_federacao, porta_federacao);
    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE;
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                     sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                     sizeof(limite));

    corpo[0] = codigo_estado;
    write_u16(corpo + 1, porta_estado);
    corpo[3] = (uint8_t)tamanho_endereco;
    memcpy(corpo + 4, endereco_anunciado, tamanho_endereco);
    if (send_frame(descritor, MSG_FED_REGISTER, corpo,
                      (uint32_t)(4u + tamanho_endereco)) < 0) {
        close(descritor);
        return -1;
    }
    recebido = recv_frame(descritor, &resposta);
    if (recebido != 1 || resposta.type != MSG_FED_REGISTER_ACK ||
        resposta.length != 1u || resposta.body[0] != 1u) {
        if (recebido == 1)
            free_frame(&resposta);
        close(descritor);
        errno = EPROTO;
        return -1;
    }
    free_frame(&resposta);
    close(descritor);
    return 0;
}

static int aceitar_federacao(int servidor, uint8_t codigo_estado)
{
    struct sockaddr_storage origem;
    socklen_t tamanho_origem = sizeof(origem);
    struct frame identificacao;
    uint8_t confirmacao = 0u;
    struct timeval limite;
    int descritor = accept(servidor, (struct sockaddr *)&origem,
                           &tamanho_origem);
    int recebido;

    if (descritor < 0)
        return -1;
    limite.tv_sec = TEMPO_ESPERA_REDE;
    limite.tv_usec = 0;
    (void)setsockopt(descritor, SOL_SOCKET, SO_RCVTIMEO, &limite,
                     sizeof(limite));
    (void)setsockopt(descritor, SOL_SOCKET, SO_SNDTIMEO, &limite,
                     sizeof(limite));
    recebido = recv_frame(descritor, &identificacao);
    if (recebido == 1 && identificacao.type == MSG_FED_HELLO &&
        identificacao.length == 1u &&
        identificacao.body[0] == codigo_estado)
        confirmacao = 1u;
    if (recebido == 1)
        free_frame(&identificacao);
    if (send_frame(descritor, MSG_FED_HELLO_ACK,
                      &confirmacao, sizeof(confirmacao)) < 0 ||
        confirmacao == 0u) {
        close(descritor);
        return -1;
    }
    return descritor;
}

static int sinalizar_pronto(int descritor, uint8_t valor);
static int aguardar_sinalizacao(int descritor, uint8_t *valor);

static int iniciar_municipios(struct municipio_local municipios[
                                  MUNICIPALITIES_PER_STATE],
                              uint8_t codigo_estado, int servidor_estado,
                              const char *diretorio_dados,
                              const char *diretorio_csv)
{
    char diretorio_municipios[PATH_MAX];
    unsigned int indice;

    if (snprintf(diretorio_municipios, sizeof(diretorio_municipios),
                 "%s/municipios", diretorio_dados) >=
        (int)sizeof(diretorio_municipios)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (ensure_directory(diretorio_municipios) < 0)
        return -1;

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        int canal_pronto[2];
        uint16_t codigo_municipio =
            (uint16_t)(codigo_estado * MUNICIPALITIES_PER_STATE + indice);
        uint16_t porta_municipio =
            (uint16_t)(PORTA_MUNICIPIO_BASE + codigo_municipio);
        char caminho_csv[PATH_MAX];
        char caminho_estoque[PATH_MAX];
        pid_t pid;
        unsigned int anterior;
        uint8_t pronto = 0u;
        int resultado_sinal;

        if (snprintf(caminho_csv, sizeof(caminho_csv),
                     "%s/municipio_%u.csv", diretorio_csv,
                     (unsigned int)codigo_municipio) >=
                (int)sizeof(caminho_csv) ||
            snprintf(caminho_estoque, sizeof(caminho_estoque),
                     "%s/municipio_%u.bin", diretorio_municipios,
                     (unsigned int)codigo_municipio) >=
                (int)sizeof(caminho_estoque)) {
            errno = ENAMETOOLONG;
            return -1;
        }
        if (pipe(canal_pronto) < 0)
            return -1;
        pid = fork();
        if (pid < 0) {
            close(canal_pronto[0]);
            close(canal_pronto[1]);
            return -1;
        }
        if (pid == 0) {
            int servidor_municipio;
            int descritor_rpc;
            close(canal_pronto[0]);
            close(servidor_estado);
            for (anterior = 0; anterior < indice; ++anterior) {
                if (municipios[anterior].descritor >= 0)
                    close(municipios[anterior].descritor);
            }
            (void)signal(SIGPIPE, SIG_IGN);
            servidor_municipio = tcp_listen(
                "127.0.0.1", porta_municipio, 1);
            pronto = servidor_municipio >= 0 ? 1u : 0u;
            if (sinalizar_pronto(canal_pronto[1], pronto) < 0 ||
                pronto == 0u) {
                if (servidor_municipio >= 0)
                    close(servidor_municipio);
                close(canal_pronto[1]);
                _exit(1);
            }
            close(canal_pronto[1]);
            descritor_rpc = accept(servidor_municipio, NULL, NULL);
            close(servidor_municipio);
            if (descritor_rpc < 0)
                _exit(1);
            (void)executar_municipio(descritor_rpc, codigo_estado,
                                     codigo_municipio, caminho_csv,
                                     caminho_estoque);
            close(descritor_rpc);
            _exit(0);
        }
        close(canal_pronto[1]);
        municipios[indice].pid = pid;
        resultado_sinal = aguardar_sinalizacao(canal_pronto[0], &pronto);
        if (resultado_sinal < 0 || pronto == 0u) {
            int erro = resultado_sinal < 0 ? errno : EADDRINUSE;
            close(canal_pronto[0]);
            (void)kill(pid, SIGTERM);
            (void)waitpid(pid, NULL, 0);
            municipios[indice].pid = -1;
            errno = erro;
            return -1;
        }
        close(canal_pronto[0]);
        municipios[indice].descritor =
            tcp_connect("127.0.0.1", porta_municipio);
        if (municipios[indice].descritor < 0) {
            int erro = errno;
            (void)kill(pid, SIGTERM);
            (void)waitpid(pid, NULL, 0);
            municipios[indice].pid = -1;
            errno = erro;
            return -1;
        }
        printf("Município %u RPC em 127.0.0.1:%u.\n",
               (unsigned int)codigo_municipio,
               (unsigned int)porta_municipio);
    }
    return 0;
}

static int validar_origem(uint64_t id_usuario, uint8_t *estado_origem,
                          uint16_t *municipio_origem)
{
    *estado_origem = user_state_id(id_usuario);
    *municipio_origem = user_municipality_id(id_usuario);
    return *municipio_origem < MAX_MUNICIPALITIES &&
           *municipio_origem / MUNICIPALITIES_PER_STATE == *estado_origem;
}

static int sinalizar_pronto(int descritor, uint8_t valor)
{
    ssize_t escritos;
    do {
        escritos = write(descritor, &valor, sizeof(valor));
    } while (escritos < 0 && errno == EINTR);
    if (escritos == (ssize_t)sizeof(valor))
        return 0;
    if (escritos >= 0)
        errno = EIO;
    return -1;
}

static int aguardar_sinalizacao(int descritor, uint8_t *valor)
{
    ssize_t lidos;
    do {
        lidos = read(descritor, valor, sizeof(*valor));
    } while (lidos < 0 && errno == EINTR);
    if (lidos == (ssize_t)sizeof(*valor))
        return 0;
    if (lidos >= 0)
        errno = EPIPE;
    return -1;
}

static int registrar_atendimento(struct dados_estado *dados,
                                 uint8_t codigo_estado,
                                 uint16_t codigo_municipio_servidor,
                                 uint64_t id_usuario,
                                 enum servico tipo_servico)
{
    uint8_t estado_origem;
    uint16_t municipio_origem;
    unsigned int indice_servico = (unsigned int)tipo_servico;
    unsigned int municipio_local_servidor;
    struct compensacoes_municipais copia_compensacoes;
    uint8_t copia_dividas[DEBT_TABLE_SIZE];

    if (indice_servico >= SERVICE_COUNT ||
        codigo_municipio_servidor >= MAX_MUNICIPALITIES ||
        codigo_municipio_servidor / MUNICIPALITIES_PER_STATE != codigo_estado ||
        !validar_origem(id_usuario, &estado_origem, &municipio_origem)) {
        errno = EINVAL;
        return -1;
    }
    if (estado_origem == codigo_estado &&
        municipio_origem == codigo_municipio_servidor)
        return 0;

    municipio_local_servidor =
        codigo_municipio_servidor % MUNICIPALITIES_PER_STATE;
    copia_compensacoes = dados->compensacoes;
    memcpy(copia_dividas, dados->dividas, sizeof(copia_dividas));

    if (estado_origem == codigo_estado) {
        unsigned int municipio_local_origem =
            municipio_origem % MUNICIPALITIES_PER_STATE;
        if (dados->compensacoes
                .saldo_interno[municipio_local_servidor][indice_servico] ==
                INT64_MAX ||
            dados->compensacoes
                .saldo_interno[municipio_local_origem][indice_servico] ==
                INT64_MIN) {
            errno = ERANGE;
            return -1;
        }
        ++dados->compensacoes
              .saldo_interno[municipio_local_servidor][indice_servico];
        --dados->compensacoes
              .saldo_interno[municipio_local_origem][indice_servico];
        if (salvar_compensacoes(dados) == 0)
            return 0;
    } else {
        unsigned int debt_index_estado =
            debt_index(estado_origem, tipo_servico);
        if (dados->dividas[debt_index_estado] == UINT8_MAX ||
            dados->compensacoes
                    .credito_externo[municipio_local_servidor]
                                    [indice_servico] == UINT64_MAX) {
            errno = ERANGE;
            return -1;
        }
        ++dados->dividas[debt_index_estado];
        ++dados->compensacoes
              .credito_externo[municipio_local_servidor][indice_servico];
        if (salvar_dividas(dados) == 0 && salvar_compensacoes(dados) == 0)
            return 0;
    }

    dados->compensacoes = copia_compensacoes;
    memcpy(dados->dividas, copia_dividas, sizeof(copia_dividas));
    (void)salvar_dividas(dados);
    (void)salvar_compensacoes(dados);
    return -1;
}

static int atender_municipio(struct dados_estado *dados,
                             uint8_t codigo_estado,
                             uint16_t codigo_municipio,
                             int descritor_municipio,
                             const struct frame *requisicao)
{
    uint8_t confirmacao = 0u;
    if (requisicao->type == MSG_MUNI_SERVICE &&
        requisicao->length == 11u && requisicao->body[8] < SERVICE_COUNT &&
        read_u16(requisicao->body + 9) == codigo_municipio &&
        registrar_atendimento(
            dados, codigo_estado, codigo_municipio,
            read_u64(requisicao->body),
            (enum servico)requisicao->body[8]) == 0) {
        confirmacao = 1u;
    }
    return send_frame(descritor_municipio, MSG_MUNI_SERVICE_ACK,
                         &confirmacao, sizeof(confirmacao));
}

static int distribuir_cota_municipal(uint32_t total,
                                     const struct compensacoes_municipais
                                         *compensacoes,
                                     enum servico servico,
                                     uint32_t cotas[MUNICIPALITIES_PER_STATE])
{
    uint64_t valores[MUNICIPALITIES_PER_STATE];
    uint64_t soma = 0u;
    uint64_t limite = (uint64_t)UINT32_MAX * MUNICIPALITIES_PER_STATE;
    unsigned int indice;

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        int64_t saldo =
            compensacoes->saldo_interno[indice][(unsigned int)servico];
        uint64_t credito =
            compensacoes->credito_externo[indice][(unsigned int)servico];
        uint64_t valor = 50u;

        if (credito > limite - valor)
            valor = limite;
        else
            valor += credito;
        if (saldo < 0) {
            uint64_t debito = (uint64_t)(-(saldo + 1)) + 1u;
            valor = debito >= valor ? 0u : valor - debito;
        } else if ((uint64_t)saldo > limite - valor) {
            valor = limite;
        } else {
            valor += (uint64_t)saldo;
        }
        valores[indice] = valor;
        soma += valor;
    }

    if (soma > total) {
        uint64_t excesso = soma - total;
        while (excesso > 0u) {
            unsigned int ativos = 0u;
            uint64_t parcela;
            uint64_t resto;
            for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice)
                if (valores[indice] > 0u)
                    ++ativos;
            if (ativos == 0u)
                break;
            parcela = excesso / ativos;
            resto = excesso % ativos;
            if (parcela == 0u) {
                for (indice = 0; indice < MUNICIPALITIES_PER_STATE &&
                                 excesso > 0u; ++indice) {
                    if (valores[indice] > 0u) {
                        --valores[indice];
                        --excesso;
                    }
                }
                continue;
            }
            for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
                uint64_t reduzir;
                if (valores[indice] == 0u)
                    continue;
                reduzir = parcela + (resto > 0u ? 1u : 0u);
                if (resto > 0u)
                    --resto;
                if (reduzir > valores[indice])
                    reduzir = valores[indice];
                valores[indice] -= reduzir;
                excesso -= reduzir;
            }
        }
    } else if (soma < total) {
        uint64_t adicional = (uint64_t)total - soma;
        uint64_t por_municipio = adicional / MUNICIPALITIES_PER_STATE;
        uint64_t resto = adicional % MUNICIPALITIES_PER_STATE;
        for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice)
            valores[indice] += por_municipio + (indice < resto ? 1u : 0u);
    }

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        if (valores[indice] > UINT32_MAX) {
            errno = ERANGE;
            return -1;
        }
        cotas[indice] = (uint32_t)valores[indice];
    }
    return 0;
}

static int receber_confirmacao_municipal(
    struct dados_estado *dados, uint8_t codigo_estado,
    uint16_t codigo_municipio, int descritor_municipio)
{
    for (;;) {
        struct frame resposta;
        int recebido = recv_frame(descritor_municipio, &resposta);
        if (recebido != 1)
            return -1;
        if (resposta.type == MSG_MUNI_SERVICE) {
            int resultado = atender_municipio(dados, codigo_estado,
                                              codigo_municipio,
                                              descritor_municipio, &resposta);
            free_frame(&resposta);
            if (resultado < 0)
                return -1;
            continue;
        }
        if (resposta.type != MSG_MUNI_ALLOCATION_ACK ||
            resposta.length != 1u || resposta.body[0] != 1u) {
            free_frame(&resposta);
            return -1;
        }
        free_frame(&resposta);
        return 0;
    }
}

static int subtrair_saldo(int64_t atual, int64_t anterior, int64_t *resultado)
{
    if ((anterior > 0 && atual < INT64_MIN + anterior) ||
        (anterior < 0 && atual > INT64_MAX + anterior)) {
        errno = ERANGE;
        return -1;
    }
    *resultado = atual - anterior;
    return 0;
}

static int distribuir_cotas(struct dados_estado *dados,
                            struct corte_mensal *corte,
                            uint8_t codigo_estado,
                            struct municipio_local municipios[
                                MUNICIPALITIES_PER_STATE],
                            const uint32_t totais[SERVICE_COUNT])
{
    uint32_t cotas[MUNICIPALITIES_PER_STATE][SERVICE_COUNT];
    unsigned int indice;
    unsigned int servico;

    for (servico = 0; servico < SERVICE_COUNT; ++servico) {
        uint32_t alocacoes[MUNICIPALITIES_PER_STATE];
        if (distribuir_cota_municipal(totais[servico],
                                      &corte->compensacoes,
                                      (enum servico)servico,
                                      alocacoes) < 0)
            return -1;
        for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice)
            cotas[indice][servico] = alocacoes[indice];
    }

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        uint8_t corpo[8];
        uint16_t codigo_municipio = (uint16_t)(
            codigo_estado * MUNICIPALITIES_PER_STATE + indice);
        if (municipios[indice].descritor < 0)
            return -1;
        write_u32(corpo, cotas[indice][CONSULTA]);
        write_u32(corpo + 4, cotas[indice][VACINA]);
        if (send_frame(municipios[indice].descritor,
                          MSG_STATE_MUNI_ALLOCATION,
                          corpo, sizeof(corpo)) < 0)
            return -1;
        if (receber_confirmacao_municipal(
                dados, codigo_estado, codigo_municipio,
                municipios[indice].descritor) < 0)
            return -1;
    }

    {
        struct dados_estado copia = *dados;
        unsigned int debt_index_estado;
        unsigned int indice_municipio;
        unsigned int tipo_servico;
        for (debt_index_estado = 0;
             debt_index_estado < DEBT_TABLE_SIZE;
             ++debt_index_estado) {
            if (dados->dividas[debt_index_estado] <
                corte->dividas[debt_index_estado]) {
                *dados = copia;
                errno = ERANGE;
                return -1;
            }
            dados->dividas[debt_index_estado] = (uint8_t)(
                dados->dividas[debt_index_estado] -
                corte->dividas[debt_index_estado]);
        }
        for (indice_municipio = 0;
             indice_municipio < MUNICIPALITIES_PER_STATE;
             ++indice_municipio) {
            for (tipo_servico = 0; tipo_servico < SERVICE_COUNT;
                 ++tipo_servico) {
                int64_t saldo_atual = dados->compensacoes
                    .saldo_interno[indice_municipio][tipo_servico];
                int64_t saldo_anterior = corte->compensacoes
                    .saldo_interno[indice_municipio][tipo_servico];
                uint64_t credito_atual = dados->compensacoes
                    .credito_externo[indice_municipio][tipo_servico];
                uint64_t credito_anterior = corte->compensacoes
                    .credito_externo[indice_municipio][tipo_servico];
                int64_t saldo_novo;
                if (credito_atual < credito_anterior ||
                    subtrair_saldo(saldo_atual, saldo_anterior,
                                   &saldo_novo) < 0) {
                    *dados = copia;
                    errno = ERANGE;
                    return -1;
                }
                dados->compensacoes
                    .saldo_interno[indice_municipio][tipo_servico] = saldo_novo;
                dados->compensacoes
                    .credito_externo[indice_municipio][tipo_servico] =
                    credito_atual - credito_anterior;
            }
        }
        if (salvar_dividas(dados) < 0 || salvar_compensacoes(dados) < 0) {
            *dados = copia;
            (void)salvar_dividas(dados);
            (void)salvar_compensacoes(dados);
            return -1;
        }
    }
    memset(corte, 0, sizeof(*corte));
    return 0;
}

static int atender_federacao(struct dados_estado *dados,
                             struct corte_mensal *corte,
                             uint8_t codigo_estado,
                             struct municipio_local municipios[
                                 MUNICIPALITIES_PER_STATE],
                             int descritor_federacao,
                             const struct frame *requisicao)
{
    if (requisicao->type == MSG_FED_TABLE_REQUEST &&
        requisicao->length == 0u) {
        if (!corte->valido) {
            corte->valido = 1;
            memcpy(corte->dividas, dados->dividas,
                   sizeof(corte->dividas));
            corte->compensacoes = dados->compensacoes;
        }
        return send_frame(descritor_federacao,
                             MSG_STATE_DEBT_TABLE,
                             corte->dividas, sizeof(corte->dividas));
    }
    if (requisicao->type == MSG_FED_ALLOCATION &&
        requisicao->length == 8u) {
        uint32_t cotas[SERVICE_COUNT];
        uint8_t confirmacao = 0u;
        cotas[CONSULTA] = read_u32(requisicao->body);
        cotas[VACINA] = read_u32(requisicao->body + 4);
        if (distribuir_cotas(dados, corte, codigo_estado, municipios,
                             cotas) == 0)
            confirmacao = 1u;
        else
            perror("Não foi possível distribuir as cotas nos Municípios");
        return send_frame(descritor_federacao, MSG_STATE_ALLOCATION_ACK,
                             &confirmacao, sizeof(confirmacao));
    }
    errno = EPROTO;
    return -1;
}

static void encerrar_municipios(
    struct municipio_local municipios[MUNICIPALITIES_PER_STATE])
{
    unsigned int indice;
    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        if (municipios[indice].descritor >= 0) {
            (void)send_frame(municipios[indice].descritor,
                                MSG_STATE_SHUTDOWN, NULL, 0u);
            close(municipios[indice].descritor);
            municipios[indice].descritor = -1;
        }
    }
    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        if (municipios[indice].pid > 0)
            (void)waitpid(municipios[indice].pid, NULL, 0);
    }
}

int main(int quantidade_argumentos, char **argumentos)
{
    const char *endereco_bind = "0.0.0.0";
    const char *endereco_anunciado = "127.0.0.1";
    const char *endpoint_federacao = NULL;
    const char *diretorio_dados = "data";
    const char *diretorio_csv = "data/csv";
    unsigned long codigo_estado_lido = MAX_STATES;
    unsigned long porta_estado_lida = 0ul;
    char endereco_federacao[TAMANHO_ENDERECO];
    uint16_t porta_federacao = 0u;
    int porta_explicita = 0;
    int registro_confirmado = 0;
    int servidor;
    int descritor_federacao = -1;
    struct municipio_local municipios[MUNICIPALITIES_PER_STATE];
    struct dados_estado dados;
    struct corte_mensal corte;
    struct sigaction acao;
    time_t proxima_tentativa = 0;
    unsigned int indice;

    for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
        municipios[indice].descritor = -1;
        municipios[indice].pid = -1;
    }
    memset(&corte, 0, sizeof(corte));
    for (indice = 1; indice < (unsigned int)quantidade_argumentos; ++indice) {
        if (strcmp(argumentos[indice], "--help") == 0) {
            uso(argumentos[0]);
            return 0;
        } else if (strcmp(argumentos[indice], "--id") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], MAX_STATES - 1u,
                               &codigo_estado_lido) < 0) {
                uso(argumentos[0]);
                return 2;
            }
        } else if (strcmp(argumentos[indice], "--port") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            if (converter_uint(argumentos[++indice], 65535ul, &porta_estado_lida) < 0 ||
                porta_estado_lida == 0ul) {
                uso(argumentos[0]);
                return 2;
            }
            porta_explicita = 1;
        } else if (strcmp(argumentos[indice], "--federacao") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endpoint_federacao = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--bind") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endereco_bind = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--anunciar") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            endereco_anunciado = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--data-dir") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            diretorio_dados = argumentos[++indice];
        } else if (strcmp(argumentos[indice], "--csv-dir") == 0 &&
                   indice + 1u < (unsigned int)quantidade_argumentos) {
            diretorio_csv = argumentos[++indice];
        } else {
            uso(argumentos[0]);
            return 2;
        }
    }
    if (codigo_estado_lido >= MAX_STATES || endpoint_federacao == NULL) {
        uso(argumentos[0]);
        return 2;
    }
    if (parse_endpoint(endpoint_federacao, endereco_federacao,
                         sizeof(endereco_federacao), &porta_federacao) < 0) {
        uso(argumentos[0]);
        return 2;
    }
    if (!porta_explicita)
        porta_estado_lida = PORTA_ESTADO_BASE + codigo_estado_lido;

    memset(&acao, 0, sizeof(acao));
    acao.sa_handler = sinalizar_encerramento;
    sigemptyset(&acao.sa_mask);
    (void)sigaction(SIGINT, &acao, NULL);
    (void)sigaction(SIGTERM, &acao, NULL);
    (void)signal(SIGPIPE, SIG_IGN);

    if (carregar_dados_estado(&dados, diretorio_dados,
                              (uint8_t)codigo_estado_lido) < 0) {
        perror("Não foi possível carregar os dados do Estado");
        return 1;
    }
    servidor = tcp_listen(endereco_bind, (uint16_t)porta_estado_lida,
                                  MUNICIPALITIES_PER_STATE);
    if (servidor < 0) {
        perror("Não foi possível abrir a porta do Estado");
        return 1;
    }
    if (iniciar_municipios(municipios, (uint8_t)codigo_estado_lido, servidor,
                           diretorio_dados, diretorio_csv) < 0) {
        perror("Não foi possível iniciar os Municípios");
        encerrar_municipios(municipios);
        close(servidor);
        return 1;
    }

    if (registrar_na_federacao(endereco_federacao,
                               porta_federacao,
                               endereco_anunciado,
                               (uint8_t)codigo_estado_lido,
                               (uint16_t)porta_estado_lida) == 0) {
        registro_confirmado = 1;
    } else {
        fprintf(stderr, "Federação ainda não disponível; o Estado tentará "
                "registrar-se novamente.\\n");
        proxima_tentativa = time(NULL) + 10;
    }

    printf("Estado %lu ouvindo em %s:%lu com %u Municípios.\n",
           codigo_estado_lido, endereco_bind, porta_estado_lida,
           MUNICIPALITIES_PER_STATE);
    fflush(stdout);
    while (continuar_executando) {
        struct pollfd descritores[2u + MUNICIPALITIES_PER_STATE];
        struct evento_descritor eventos[2u + MUNICIPALITIES_PER_STATE];
        nfds_t quantidade = 0;
        int resultado;
        int espera = 1000;

        descritores[quantidade].fd = servidor;
        descritores[quantidade].events = POLLIN;
        descritores[quantidade].revents = 0;
        eventos[quantidade].type = EVENTO_SERVIDOR;
        eventos[quantidade++].indice = 0u;

        if (descritor_federacao >= 0) {
            descritores[quantidade].fd = descritor_federacao;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            eventos[quantidade].type = EVENTO_FEDERACAO;
            eventos[quantidade++].indice = 0u;
        }
        for (indice = 0; indice < MUNICIPALITIES_PER_STATE; ++indice) {
            if (municipios[indice].descritor < 0)
                continue;
            descritores[quantidade].fd = municipios[indice].descritor;
            descritores[quantidade].events = POLLIN | POLLHUP | POLLERR;
            descritores[quantidade].revents = 0;
            eventos[quantidade].type = EVENTO_MUNICIPIO;
            eventos[quantidade++].indice = indice;
        }
        if (!registro_confirmado && time(NULL) >= proxima_tentativa)
            espera = 0;
        resultado = poll(descritores, quantidade, espera);
        if (resultado < 0 && errno != EINTR) {
            perror("poll");
            break;
        }
        if (!registro_confirmado && time(NULL) >= proxima_tentativa) {
            if (registrar_na_federacao(endereco_federacao,
                                       porta_federacao,
                                       endereco_anunciado,
                                       (uint8_t)codigo_estado_lido,
                                       (uint16_t)porta_estado_lida) == 0) {
                registro_confirmado = 1;
                fprintf(stderr, "Estado %lu registrado na Federação.\n",
                        codigo_estado_lido);
            } else {
                proxima_tentativa = time(NULL) + 10;
            }
        }
        if (resultado <= 0)
            continue;
        {
            nfds_t posicao;
            for (posicao = 0; posicao < quantidade; ++posicao) {
                if (descritores[posicao].revents == 0)
                    continue;
                if (eventos[posicao].type == EVENTO_SERVIDOR &&
                    (descritores[posicao].revents & POLLIN) != 0) {
                    int novo_descritor =
                        aceitar_federacao(servidor,
                                          (uint8_t)codigo_estado_lido);
                    if (novo_descritor >= 0) {
                        if (descritor_federacao >= 0)
                            close(descritor_federacao);
                        descritor_federacao = novo_descritor;
                        registro_confirmado = 1;
                        fprintf(stderr,
                                "Federação conectada ao Estado %lu.\n",
                                codigo_estado_lido);
                        break;
                    }
                } else if (eventos[posicao].type == EVENTO_FEDERACAO) {
                    if ((descritores[posicao].revents &
                         (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                        close(descritor_federacao);
                        descritor_federacao = -1;
                        registro_confirmado = 0;
                        proxima_tentativa = time(NULL) + 10;
                    } else if ((descritores[posicao].revents & POLLIN) != 0) {
                        struct frame requisicao;
                        int recebido =
                            recv_frame(descritor_federacao, &requisicao);
                        if (recebido != 1 ||
                            atender_federacao(&dados, &corte,
                                              (uint8_t)codigo_estado_lido,
                                              municipios,
                                              descritor_federacao,
                                              &requisicao) < 0) {
                            if (recebido == 1)
                                free_frame(&requisicao);
                            close(descritor_federacao);
                            descritor_federacao = -1;
                            registro_confirmado = 0;
                            proxima_tentativa = time(NULL) + 10;
                        } else {
                            free_frame(&requisicao);
                        }
                    }
                } else if (eventos[posicao].type == EVENTO_MUNICIPIO) {
                    unsigned int indice_municipio = eventos[posicao].indice;
                    if ((descritores[posicao].revents &
                         (POLLHUP | POLLERR | POLLNVAL)) != 0) {
                        close(municipios[indice_municipio].descritor);
                        municipios[indice_municipio].descritor = -1;
                    } else if ((descritores[posicao].revents & POLLIN) != 0) {
                        struct frame requisicao;
                        int recebido = recv_frame(
                            municipios[indice_municipio].descritor, &requisicao);
                        uint16_t codigo_municipio = (uint16_t)(
                            codigo_estado_lido * MUNICIPALITIES_PER_STATE +
                            indice_municipio);
                        if (recebido != 1 ||
                            atender_municipio(&dados,
                                              (uint8_t)codigo_estado_lido,
                                              codigo_municipio,
                                              municipios[indice_municipio]
                                                  .descritor,
                                              &requisicao) < 0) {
                            if (recebido == 1)
                                free_frame(&requisicao);
                            close(municipios[indice_municipio].descritor);
                            municipios[indice_municipio].descritor = -1;
                        } else {
                            free_frame(&requisicao);
                        }
                    }
                }
            }
        }
    }

    if (descritor_federacao >= 0)
        close(descritor_federacao);
    encerrar_municipios(municipios);
    close(servidor);
    return 0;
}
