#include "municipio.h"

#include "variaveis_gerais.h"
#include "mensagens_binarias.h"
#include "persistencia_arquivos.h"
#include "rpc.h"

#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define PRAZO_RPC_MS 5000
#define INTERVALO_TENTATIVA_MS 1000
#define INTERVALO_VERIFICAR_ESTADO_MS 100

struct transmicao_municipal {
    uint32_t id_transmicao;
    uint64_t id_usuario;
    uint8_t servico;
    uint8_t situacao;
    uint16_t motivo_rejeicao;
};

struct cabecalho_arquivo { // parte fixa do binário próprio do município
    int64_t estoque_disponivel[QUANTIDADE_SERVICOS];
    int64_t estoque_reservado[QUANTIDADE_SERVICOS]; // unidades comprometidas em pedidos pendentes
    uint64_t obrigacoes_pendentes[QUANTIDADE_SERVICOS];
    uint32_t sequencia_transmicoes; // sequência persistida para evitar reutilização de ids
    uint64_t ultima_linha_csv; // posição para retomar o csv
    uint64_t ultimo_ciclo_aplicado;
    uint64_t quantidade_historico;
    uint64_t quantidade_fila;
};

struct dados_municipio {
    struct cabecalho_arquivo estado;
    struct transmicao_municipal *historico; // mantém o resultado após a remoção da fila
    size_t quantidade_historico;
    size_t capacidade_historico;
    uint32_t *fila; // ids pendentes em ordem de chegada
    size_t quantidade_fila;
    size_t capacidade_fila;
};

static struct {
    struct dados_municipio *dados;
    const char *caminho;
    uint16_t municipio;
} contexto_rpc;

static int reservar_historico(struct dados_municipio *dados) {
    size_t nova_capacidade;
    struct transmicao_municipal *novo;

    if (dados->quantidade_historico < dados->capacidade_historico)
        return 0;
    nova_capacidade = dados->capacidade_historico == 0u ? 16u : dados->capacidade_historico * 2u;
    if (nova_capacidade > SIZE_MAX / sizeof(*novo)) {
        errno = EOVERFLOW;
        return -1;
    }
    novo = realloc(dados->historico, nova_capacidade * sizeof(*novo));
    if (novo == NULL)
        return -1;
    dados->historico = novo;
    dados->capacidade_historico = nova_capacidade;
    return 0;
}

static int reservar_fila(struct dados_municipio *dados) {
    size_t nova_capacidade;
    uint32_t *novo;

    if (dados->quantidade_fila < dados->capacidade_fila)
        return 0;
    nova_capacidade = dados->capacidade_fila == 0u ? 16u : dados->capacidade_fila * 2u;
    if (nova_capacidade > SIZE_MAX / sizeof(*novo)) {
        errno = EOVERFLOW;
        return -1;
    }
    novo = realloc(dados->fila, nova_capacidade * sizeof(*novo));
    if (novo == NULL)
        return -1;
    dados->fila = novo;
    dados->capacidade_fila = nova_capacidade;
    return 0;
}

static int salvar_dados(const char *caminho, struct dados_municipio *dados) {
    dados->estado.quantidade_historico = dados->quantidade_historico;
    dados->estado.quantidade_fila = dados->quantidade_fila;
    struct arquivo colecoes[] = { {&dados->estado.quantidade_historico, sizeof(*dados->historico), dados->historico}, {&dados->estado.quantidade_fila, sizeof(*dados->fila), dados->fila} };
    return salvar_colecoes(caminho, &dados->estado, sizeof(dados->estado), colecoes, 2u);
}

static char *aparar_espacos(char *texto) {
    char *fim = texto;

    for (char *atual = texto; *atual != '\0'; ++atual) {
        char caractere = *atual;
        if (caractere != ' ' && caractere != '\t' && caractere != '\r' && caractere != '\n' && caractere != '\v' && caractere != '\f') {
            fim = atual + 1;
        } else if (atual == texto) {
            ++texto;
            fim = texto;
        }
    }
    *fim = '\0';
    return texto;
}

static int interpretar_servico(char *texto, enum servico *servico) {
    char *limpo = aparar_espacos(texto);

    if (strcmp(limpo, "0") == 0) { // código de consulta no csv
        *servico = CONSULTA;
        return 0;
    }
    if (strcmp(limpo, "1") == 0) { // código de vacina no csv
        *servico = VACINA;
        return 0;
    }
    return -1;
}

static int validar_id_usuario(uint64_t id_usuario) {
    uint8_t estado_origem = estado_usuario(id_usuario);
    uint16_t municipio_origem = municipio_usuario(id_usuario);

    return municipio_origem < LIMITE_MUNICIPIOS && municipio_origem / MUNICIPIOS_POR_ESTADO == estado_origem;
}

static int validar_dados_municipais(const struct dados_municipio *dados, uint16_t municipio_id_global) {
    int64_t reservas[QUANTIDADE_SERVICOS] = {0};
    size_t indice_fila = 0u;

    if (municipio_id_global >= LIMITE_MUNICIPIOS || dados->estado.sequencia_transmicoes > MASCARA_SEQUENCIA_TRANSMICAO || dados->estado.sequencia_transmicoes != dados->quantidade_historico || dados->estado.estoque_disponivel[CONSULTA] < 0 || dados->estado.estoque_disponivel[VACINA] < 0 || dados->estado.estoque_reservado[CONSULTA] < 0 || dados->estado.estoque_reservado[VACINA] < 0) {
        errno = EINVAL;
        return -1;
    }

    for (size_t indice = 0; indice < dados->quantidade_historico; ++indice) {
        const struct transmicao_municipal *transmicao = &dados->historico[indice];
        uint32_t sequencia = (uint32_t)indice + 1u;

        if (transmicao->id_transmicao != criar_id_transmicao(municipio_id_global, sequencia) || transmicao->servico >= QUANTIDADE_SERVICOS || transmicao->situacao > TRANSMICAO_REJEITADA || !validar_id_usuario(transmicao->id_usuario)) {
            errno = EINVAL;
            return -1;
        }
        if (transmicao->situacao != TRANSMICAO_PENDENTE)
            continue;
        if (indice_fila >= dados->quantidade_fila || dados->fila[indice_fila] != transmicao->id_transmicao || reservas[transmicao->servico] == INT64_MAX) {
            errno = EINVAL;
            return -1;
        }
        ++reservas[transmicao->servico]; // cada pedido pendente reserva 1 unidade
        ++indice_fila;
    }

    if (indice_fila != dados->quantidade_fila || dados->estado.estoque_reservado[CONSULTA] != reservas[CONSULTA] || dados->estado.estoque_reservado[VACINA] != reservas[VACINA]) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int carregar_dados(const char *caminho, uint16_t municipio_id_global, struct dados_municipio *dados) {
    memset(dados, 0, sizeof(*dados));
    struct arquivo colecoes[] = { {&dados->estado.quantidade_historico, sizeof(*dados->historico), NULL}, {&dados->estado.quantidade_fila, sizeof(*dados->fila), NULL} };
    int resultado = carregar_colecoes(caminho, &dados->estado, sizeof(dados->estado), 0, colecoes, 2u);
    if (resultado == 0) { // inicia com 50 por serviço ao criar o binário
        dados->estado.estoque_disponivel[CONSULTA] = COTA_INICIAL_MUNICIPIO;
        dados->estado.estoque_disponivel[VACINA] = COTA_INICIAL_MUNICIPIO;
        return salvar_dados(caminho, dados);
    }
    if (resultado < 0)
        return -1;
    if (dados->estado.sequencia_transmicoes != dados->estado.quantidade_historico) {
        free(colecoes[0].registros);
        free(colecoes[1].registros);
        errno = EINVAL;
        return -1;
    }
    dados->quantidade_historico = (size_t)dados->estado.quantidade_historico;
    dados->quantidade_fila = (size_t)dados->estado.quantidade_fila;
    dados->capacidade_historico = dados->quantidade_historico;
    dados->capacidade_fila = dados->quantidade_fila;
    dados->historico = colecoes[0].registros;
    dados->fila = colecoes[1].registros;
    if (validar_dados_municipais(dados, municipio_id_global) < 0) {
        int erro = errno;
        free(dados->historico);
        free(dados->fila);
        dados->historico = NULL;
        dados->fila = NULL;
        errno = erro;
        return -1;
    }
    return 0;
}

static void liberar_dados(struct dados_municipio *dados) {
    free(dados->historico);
    free(dados->fila);
    memset(dados, 0, sizeof(*dados));
}

static struct transmicao_municipal *localizar_transmicao(struct dados_municipio *dados, uint32_t id_transmicao) {
    uint32_t sequencia = id_transmicao & MASCARA_SEQUENCIA_TRANSMICAO; // isola a sequência com &
    if (sequencia > 0u && sequencia <= dados->quantidade_historico && dados->historico[sequencia - 1u].id_transmicao == id_transmicao)
        return &dados->historico[sequencia - 1u];
    return NULL;
}

static int enviar_requisicao(int cliente, uint32_t id_chamada, uint32_t programa_estado, const struct transmicao_municipal *transmicao, uint16_t municipio_id_global) {
    uint8_t corpo[15];
    escrever_u32(corpo, transmicao->id_transmicao);
    escrever_u64(corpo + 4, transmicao->id_usuario); // carrega a origem do usuário no id
    corpo[12] = transmicao->servico;
    escrever_u16(corpo + 13, municipio_id_global);
    return rpc_enviar(cliente, id_chamada, programa_estado, MSG_PEDIDO_MUNICIPAL, corpo, sizeof(corpo));
}

static int aplicar_estoques(uint16_t municipio_id_global, const struct quadro *requisicao, struct dados_municipio *dados, const char *caminho_estoque, uint8_t confirmacao[11]) {
    uint64_t id_ciclo;
    uint64_t estoque_consultas;
    uint64_t estoque_vacinas;
    uint16_t municipio_recebedor;

    if (requisicao->tamanho != 42u) { // rejeita reposição com formato inválido
        errno = EPROTO;
        return -1;
    }
    municipio_recebedor = ler_u16(requisicao->corpo); // extrai o destino do quadro
    id_ciclo = ler_u64(requisicao->corpo + 34);
    estoque_consultas = ler_u64(requisicao->corpo + 2);
    estoque_vacinas = ler_u64(requisicao->corpo + 10);
    if (municipio_recebedor != municipio_id_global || id_ciclo == 0u || id_ciclo < dados->estado.ultimo_ciclo_aplicado || estoque_consultas > INT64_MAX || estoque_vacinas > INT64_MAX) {
        errno = EPROTO;
        return -1;
    }
    if (id_ciclo > dados->estado.ultimo_ciclo_aplicado) { // aplica somente ciclos novos
        struct cabecalho_arquivo anterior = dados->estado;
        // troca todo o estoque e mantém as reservas pendentes
        dados->estado.estoque_disponivel[CONSULTA] = (int64_t)estoque_consultas;
        dados->estado.estoque_disponivel[VACINA] = (int64_t)estoque_vacinas;
        // registra as obrigações informadas na reposição
        dados->estado.obrigacoes_pendentes[CONSULTA] = ler_u64(requisicao->corpo + 18);
        dados->estado.obrigacoes_pendentes[VACINA] = ler_u64(requisicao->corpo + 26);
        dados->estado.ultimo_ciclo_aplicado = id_ciclo;
        if (salvar_dados(caminho_estoque, dados) < 0) {
            dados->estado = anterior; // desfaz a reposição se a gravação falhar
            return -1;
        }
        printf("[Município %u] estoques atualizados: %" PRId64 " consultas, %" PRId64 " vacinas.\n", municipio_id_global, dados->estado.estoque_disponivel[CONSULTA], dados->estado.estoque_disponivel[VACINA]);
        fflush(stdout);
    }
    escrever_u16(confirmacao, municipio_id_global); // confirma a aplicação do estoque gravado
    confirmacao[2] = 1u;
    escrever_u64(confirmacao + 3, id_ciclo);
    return 0;
}

static int atender_rpc_municipio(uint32_t procedimento, const uint8_t *pedido, uint32_t tamanho, uint8_t *resposta, uint32_t *tamanho_resposta) {
    struct quadro mensagem = {(uint8_t)procedimento, tamanho, (uint8_t *)pedido};
    if (procedimento != MSG_REPOSICAO_MUNICIPAL)
        return -1;
    *tamanho_resposta = 11u;
    return aplicar_estoques(contexto_rpc.municipio, &mensagem, contexto_rpc.dados, contexto_rpc.caminho, resposta);
}

static int consultar_transmicao(int cliente, uint32_t id_chamada, uint32_t programa_estado, uint32_t id_transmicao, uint16_t municipio_id_global) {
    uint8_t corpo[6];
    escrever_u32(corpo, id_transmicao);
    escrever_u16(corpo + 4, municipio_id_global);
    return rpc_enviar(cliente, id_chamada, programa_estado, MSG_CONSULTA_TRANSMICAO, corpo, sizeof(corpo));
}

static int concluir_transmicao(struct dados_municipio *dados, uint32_t id_transmicao, uint8_t situacao, uint16_t motivo_rejeicao, const char *caminho_estoque) {
    struct transmicao_municipal *transmicao = localizar_transmicao(dados, id_transmicao);

    if (transmicao == NULL || transmicao->situacao != TRANSMICAO_PENDENTE)
        return 0;
    if (situacao == TRANSMICAO_PENDENTE) // mantém a reserva enquanto o estado processa
        return 0;
    if (transmicao->servico >= QUANTIDADE_SERVICOS || dados->estado.estoque_reservado[transmicao->servico] <= 0) {
        errno = EINVAL;
        return -1;
    }
    if (dados->quantidade_fila == 0u || dados->fila[0] != id_transmicao) { // conclui pela ordem da fila
        errno = EINVAL;
        return -1;
    }
    if (situacao == TRANSMICAO_CONCLUIDA) // consome 1 unidade após confirmação definitiva
        --dados->estado.estoque_disponivel[transmicao->servico];
    --dados->estado.estoque_reservado[transmicao->servico]; // libera a reserva também na rejeição
    transmicao->situacao = situacao;
    transmicao->motivo_rejeicao = motivo_rejeicao;
    // retira o pedido da fila e mantém seu resultado no histórico
    memmove(dados->fila, dados->fila + 1u, (dados->quantidade_fila - 1u) * sizeof(*dados->fila));
    --dados->quantidade_fila;
    return salvar_dados(caminho_estoque, dados);
}

static int interpretar_linha_csv(char *linha, uint16_t municipio_id_global, uint64_t numero_linha, uint64_t *id_usuario, enum servico *servico) {
    char *separador;
    char *texto_id;
    char *fim_id;
    char *texto_servico;
    unsigned long long id_convertido;

    texto_id = aparar_espacos(linha);
    if (*texto_id == '\0' || *texto_id == '#') // pula linhas vazias ou comentadas
        return 0;
    separador = strchr(texto_id, ',');
    if (separador == NULL) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64 " sem vírgula.\n", municipio_id_global, numero_linha);
        return 0;
    }
    *separador = '\0'; // separa o id e o serviço no próprio buffer
    texto_id = aparar_espacos(texto_id);
    texto_servico = aparar_espacos(separador + 1);
    if (strchr(texto_servico, ',') != NULL) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64 " possui colunas extras.\n", municipio_id_global, numero_linha);
        return 0;
    }
    if (strcmp(texto_id, "user_id") == 0) // pula o cabeçalho do csv
        return 0;
    errno = 0; // permite detectar erro da conversão atual
    id_convertido = strtoull(texto_id, &fim_id, 10);
    if (errno == ERANGE || texto_id[0] == '-' || texto_id[0] == '\0' || *fim_id != '\0' || interpretar_servico(texto_servico, servico) < 0 || !validar_id_usuario((uint64_t)id_convertido)) {
        fprintf(stderr, "[Município %u] CSV linha %" PRIu64 " inválida.\n", municipio_id_global, numero_linha);
        return 0;
    }
    *id_usuario = (uint64_t)id_convertido;
    return 1;
}

static int reservar_atendimento(struct dados_municipio *dados, uint16_t municipio_id_global, uint64_t id_usuario, enum servico servico) {
    struct transmicao_municipal transmicao;

    // a sequência precisa caber em 19 bits
    if (dados->estado.sequencia_transmicoes == MASCARA_SEQUENCIA_TRANSMICAO) {
        errno = EOVERFLOW;
        return -1;
    }
    if (reservar_historico(dados) < 0 || reservar_fila(dados) < 0)
        return -1;
    ++dados->estado.sequencia_transmicoes; // atribui nova sequência ao pedido
    transmicao.id_transmicao = criar_id_transmicao(municipio_id_global, dados->estado.sequencia_transmicoes);
    transmicao.id_usuario = id_usuario;
    transmicao.servico = (uint8_t)servico;
    transmicao.situacao = TRANSMICAO_PENDENTE;
    transmicao.motivo_rejeicao = 0u;
    dados->historico[dados->quantidade_historico++] = transmicao;
    dados->fila[dados->quantidade_fila++] = transmicao.id_transmicao; // agenda o envio pelo id
    ++dados->estado.estoque_reservado[servico]; // reserva a cota até a resposta final
    return 0;
}

static int processar_linha_csv(uint8_t codigo_estado, uint16_t municipio_id_global, struct dados_municipio *dados, const char *caminho_estoque, char *linha, uint64_t numero_linha) {
    uint64_t id_usuario;
    enum servico servico;
    int linha_valida;

    if (numero_linha <= dados->estado.ultima_linha_csv) // pula linhas já gravadas
        return 0;
    linha_valida = interpretar_linha_csv(linha, municipio_id_global, numero_linha, &id_usuario, &servico);
    if (linha_valida) {
        // disponibilidade real = estoque disponível - unidades reservadas
        if (dados->estado.estoque_disponivel[servico] - dados->estado.estoque_reservado[servico] <= 0) {
            printf("[Estado %u, município %u] %s indisponível para o usuário %" PRIu64 ".\n", codigo_estado, municipio_id_global, servico == CONSULTA ? "consulta" : "vacina", id_usuario);
        } else if (reservar_atendimento(dados, municipio_id_global, id_usuario, servico) < 0) {
            return -1;
        }
    }
    dados->estado.ultima_linha_csv = numero_linha; // grava o avanço e os ids antes do envio
    if (salvar_dados(caminho_estoque, dados) < 0)
        return -1;
    if (linha_valida)
        printf("[Município %u] usuário %" PRIu64 ", Estado de origem %u, município de origem %u.\n", municipio_id_global, id_usuario, estado_usuario(id_usuario), municipio_usuario(id_usuario));
    return 0;
}

static int consumir_csv(uint8_t codigo_estado, uint16_t municipio_id_global, struct dados_municipio *dados, const char *caminho_csv, const char *caminho_estoque) {
    FILE *arquivo;
    char *linha = NULL;
    size_t capacidade = 0u;
    uint64_t numero_linha = 0;
    ssize_t tamanho;

    arquivo = fopen(caminho_csv, "r");
    if (arquivo == NULL)
        return errno == ENOENT ? 0 : -1; // csv ausente significa fila sem novos pedidos
    while ((tamanho = getline(&linha, &capacidade, arquivo)) >= 0) {
        ++numero_linha; // conta também linhas vazias e cabeçalhos
        if (processar_linha_csv(codigo_estado, municipio_id_global, dados, caminho_estoque, linha, numero_linha) < 0) {
            free(linha);
            fclose(arquivo);
            return -1;
        }
    }
    if (ferror(arquivo)) { // distingue falha de leitura do fim do arquivo
        free(linha);
        fclose(arquivo);
        return -1;
    }
    free(linha);
    fclose(arquivo);
    return 0;
}

static int64_t tempo_ms(void) {
    struct timespec agora;
    if (clock_gettime(CLOCK_MONOTONIC, &agora) < 0)
        return -1;
    return (int64_t)agora.tv_sec * 1000 + agora.tv_nsec / 1000000;
}

static int processar_eventos(int cliente, int sinais, uint32_t programa_estado, pid_t pid_estado, uint16_t municipio_id_global, struct dados_municipio *dados, const char *caminho_estoque) {
    const size_t total_envios = dados->quantidade_fila;
    size_t enviados = 0u;
    uint32_t id_chamada = (uint32_t)getpid();
    uint32_t id_transmicao = 0u;
    int64_t proximo_evento = 0;
    int aguardando = 0;

    while (getppid() == pid_estado) { // encerra se o estado sair
        int64_t agora = tempo_ms();
        int espera = INTERVALO_VERIFICAR_ESTADO_MS;
        int enviando = enviados < total_envios;
        if (agora < 0)
            return -1;
        if (dados->quantidade_fila > 0u && agora >= proximo_evento) {
            if (aguardando) { // prazo da resposta esgotado
                aguardando = 0;
                proximo_evento = agora + INTERVALO_TENTATIVA_MS;
            } else {
                id_transmicao = dados->fila[enviando ? enviados : 0u]; // envia todos antes de consultar
                struct transmicao_municipal *transmicao = localizar_transmicao(dados, id_transmicao);
                if (transmicao == NULL) {
                    errno = EINVAL;
                    return -1;
                }
                ++id_chamada; // cada chamada rpc tem id próprio e reutiliza a transmição
                int resultado = enviando ? enviar_requisicao(cliente, id_chamada, programa_estado, transmicao, municipio_id_global) : consultar_transmicao(cliente, id_chamada, programa_estado, id_transmicao, municipio_id_global);
                aguardando = resultado == 0;
                // agenda o prazo da resposta ou a próxima tentativa
                proximo_evento = agora + (aguardando ? PRAZO_RPC_MS : INTERVALO_TENTATIVA_MS);
            }
        }
        // limita o poll ao prazo do próximo pedido
        if (dados->quantidade_fila > 0u && proximo_evento - agora < espera)
            espera = (int)(proximo_evento - agora);
        // sinais, reposições e respostas
        struct pollfd eventos[] = { {sinais, POLLIN, 0}, {rpc_descritor(), POLLIN, 0}, {aguardando ? cliente : -1, POLLIN, 0} };
        int prontos = poll(eventos, 3u, espera);
        if (prontos < 0 && errno != EINTR) // só abandona o laço em falha real
            return -1;
        if (prontos <= 0)
            continue;
        if ((eventos[0].revents & POLLIN) != 0) // recebe o pedido de encerramento
            return 0;
        if ((eventos[1].revents & POLLIN) != 0) // atende reposição enquanto espera resposta
            rpc_atender();
        if ((eventos[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 || (eventos[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 || (eventos[2].revents & POLLNVAL) != 0) {
            errno = EIO;
            return -1;
        }
        if (eventos[2].revents == 0)
            continue;
        uint8_t resposta[7];
        int recebido = rpc_receber(cliente, id_chamada, resposta, sizeof(resposta));
        if (recebido == 0) // continua esperando a resposta da chamada atual
            continue;
        aguardando = 0;
        proximo_evento = agora + INTERVALO_TENTATIVA_MS;
        // tenta novamente após resposta incompatível
        if (recebido < 0 || ler_u32(resposta) != id_transmicao || resposta[4] > TRANSMICAO_REJEITADA)
            continue;
        if (enviando) {
            ++enviados; // o recebimento inicial permite enviar o próximo pedido
            proximo_evento = 0;
        } else if (resposta[4] != TRANSMICAO_PENDENTE) {
            // a consulta posterior traz o resultado definitivo do atendimento
            if (concluir_transmicao(dados, id_transmicao, resposta[4], ler_u16(resposta + 5), caminho_estoque) < 0)
                return -1;
            proximo_evento = 0;
        }
    }
    return 0;
}

int executar_municipio(int canal_pronto, uint8_t codigo_estado, uint16_t porta_rpc_estado, uint16_t codigo_municipio, pid_t pid_estado, const char *caminho_csv, const char *caminho_estoque) {
    struct dados_municipio dados;
    uint8_t pronto = 1u;
    int resultado = -1;

    int sinais = abrir_sinais_encerramento();
    if (sinais < 0) {
        perror("Não foi possível monitorar os sinais do Município");
        close(canal_pronto);
        return 1;
    }
    if (carregar_dados(caminho_estoque, codigo_municipio, &dados) < 0) {
        perror("Não foi possível carregar os dados municipais");
        close(canal_pronto);
        close(sinais);
        return 1;
    }
    printf("[Município %u] estoque inicial: %" PRId64 " consultas, %" PRId64 " vacinas.\n", codigo_municipio, dados.estado.estoque_disponivel[CONSULTA], dados.estado.estoque_disponivel[VACINA]);
    fflush(stdout);
    contexto_rpc.dados = &dados;
    contexto_rpc.caminho = caminho_estoque;
    contexto_rpc.municipio = codigo_municipio;
    if (rpc_iniciar(RPC_PROGRAMA_MUNICIPIO(codigo_municipio), atender_rpc_municipio) < 0) {
        perror("Não foi possível registrar RPC municipal; verifique o rpcbind");
        close(canal_pronto);
        close(sinais);
        liberar_dados(&dados);
        return 1;
    }
    int cliente = rpc_abrir_cliente(porta_rpc_estado);
    if (cliente >= 0 && write(canal_pronto, &pronto, 1u) == 1) // avisa ao estado que pode prosseguir
        resultado = 0;
    if (resultado < 0)
        perror("Não foi possível iniciar o cliente RPC municipal");
    close(canal_pronto);
    if (resultado == 0) {
        resultado = consumir_csv(codigo_estado, codigo_municipio, &dados, caminho_csv, caminho_estoque);
        if (resultado == 0)
            resultado = processar_eventos(cliente, sinais, RPC_PROGRAMA_ESTADO(codigo_estado), pid_estado, codigo_municipio, &dados, caminho_estoque);
        if (resultado < 0)
            perror("Falha no processamento municipal");
    }
    if (cliente >= 0)
        close(cliente);
    close(sinais);
    rpc_encerrar();
    liberar_dados(&dados);
    return resultado < 0 ? 1 : 0;
}
