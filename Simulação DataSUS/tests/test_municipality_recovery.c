#define _POSIX_C_SOURCE 200809L
#include "common/model.h"
#include "common/domain.h"
#include "common/network.h"
#include "common/persistence.h"
#include "municipio/municipio.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STORE_MAGIC UINT32_C(0x4d554e32)
#define STORE_VERSION 8u
#define STORE_VERSION_V7 7u
#define TEST_MUNICIPIO 301u
#define TEST_ESTADO 30u

struct store_header_test {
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

/* Cabeçalho da versão 3, antes dos campos idempotentes de repasse v4. */
struct store_header_v3_test {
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

struct service_record_test {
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

struct operation_test {
    uint32_t id_operacao;
    uint32_t reservado_id;
    uint64_t id_usuario;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t reservado[5];
};

struct service_record_v3_test {
    uint64_t id_registro;
    uint64_t id_operacao;
    uint64_t id_usuario;
    int64_t instante_unix;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t status;
    uint32_t reservado;
};

struct operation_v3_test {
    uint64_t id_operacao;
    uint64_t id_usuario;
    uint16_t municipio_atendimento;
    uint8_t servico;
    uint8_t reservado[5];
};

/* O servidor RPC real é iniciado pelo processo Estado. Este stub mantém o
 * teste municipal isolado e valida a fila enquanto o Estado está indisponível. */
int estado_registrar_rpc(uint32_t op, uint64_t user, uint16_t muni, uint8_t svc)
{
    (void)op; (void)user; (void)muni; (void)svc;
    return -1;
}

static void pausa_ms(long milissegundos)
{
    struct timespec espera;
    espera.tv_sec = milissegundos / 1000L;
    espera.tv_nsec = (milissegundos % 1000L) * 1000000L;
    (void)nanosleep(&espera, NULL);
}

static int escrever_pronto(int fd, uint8_t valor)
{
    ssize_t n;
    do { n = write(fd, &valor, 1u); } while (n < 0 && errno == EINTR);
    return n == 1 ? 0 : -1;
}

static pid_t iniciar_municipio(uint16_t porta, const char *csv,
                               const char *estoque)
{
    int pipe_pronto[2];
    pid_t pid;
    uint8_t pronto = 0u;
    ssize_t n;
    if (pipe(pipe_pronto) < 0)
        return -1;
    pid = fork();
    if (pid < 0) {
        close(pipe_pronto[0]); close(pipe_pronto[1]);
        return -1;
    }
    if (pid == 0) {
        int servidor;
        close(pipe_pronto[0]);
        (void)signal(SIGPIPE, SIG_IGN);
        servidor = tcp_listen("127.0.0.1", porta, 2);
        (void)escrever_pronto(pipe_pronto[1], servidor >= 0 ? 1u : 0u);
        close(pipe_pronto[1]);
        if (servidor < 0)
            _exit(2);
        (void)executar_municipio(servidor, TEST_ESTADO, TEST_MUNICIPIO,
                                 csv, estoque);
        close(servidor);
        _exit(0);
    }
    close(pipe_pronto[1]);
    do { n = read(pipe_pronto[0], &pronto, 1u); }
    while (n < 0 && errno == EINTR);
    close(pipe_pronto[0]);
    if (n != 1 || pronto == 0u) {
        (void)kill(pid, SIGKILL);
        (void)waitpid(pid, NULL, 0);
        errno = EIO;
        return -1;
    }
    return pid;
}

static int carregar_header(const char *caminho, struct store_header_test *h,
                           struct service_record_test *registros,
                           size_t max_registros,
                           struct operation_test *ops, size_t max_ops)
{
    FILE *f = fopen(caminho, "rb");
    struct stat st;
    size_t n;
    off_t esperado;
    if (f == NULL)
        return -1;
    if (fstat(fileno(f), &st) < 0 || fread(h, sizeof(*h), 1u, f) != 1u) {
        fclose(f);
        return -1;
    }
    if (h->marca != STORE_MAGIC || h->versao != STORE_VERSION ||
        h->quantidade_pendentes > max_ops ||
        h->quantidade_registros > max_registros) {
        fclose(f);
        errno = EINVAL;
        return -1;
    }
    if (h->quantidade_registros != 0u) {
        n = fread(registros, sizeof(*registros), h->quantidade_registros, f);
        if (n != h->quantidade_registros) {
            fclose(f);
            errno = EIO;
            return -1;
        }
    }
    if (h->quantidade_pendentes != 0u) {
        n = fread(ops, sizeof(*ops), h->quantidade_pendentes, f);
        if (n != h->quantidade_pendentes) {
            fclose(f);
            errno = EIO;
            return -1;
        }
    }
    esperado = (off_t)(sizeof(*h) +
        (size_t)h->quantidade_registros * sizeof(*registros) +
        (size_t)h->quantidade_pendentes * sizeof(*ops));
    fclose(f);
    if (esperado != st.st_size) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

static int aguardar_estado(const char *path, uint32_t consultas,
                           uint32_t vacinas, uint32_t pendentes,
                           long max_tentativas)
{
    long tentativa;
    for (tentativa = 0; tentativa < max_tentativas; ++tentativa) {
        struct store_header_test h;
        struct service_record_test registros[8];
        struct operation_test ops[8];
        if (carregar_header(path, &h, registros, 8u, ops, 8u) == 0 &&
            h.estoque_disponivel[CONSULTA] == (int64_t)consultas &&
            h.estoque_disponivel[VACINA] == (int64_t)vacinas &&
            h.quantidade_pendentes == pendentes)
            return 0;
        pausa_ms(100);
    }
    return -1;
}

int main(void)
{
    char diretorio[] = "/tmp/aed-municipio-recovery.XXXXXX";
    char csv[1024];
    char estoque[1024];
    char pasta_csv[512];
    char pasta_data[512];
    char linha[128];
    uint16_t porta = (uint16_t)(25000u + ((unsigned int)getpid() % 30000u));
    uint64_t usuario = make_user_id(1u, 30u, 300u);
    FILE *arquivo;
    struct store_header_test header;
    struct service_record_test registros[8];
    struct operation_test ops[8];
    pid_t pid;
    int status;

    if (mkdtemp(diretorio) == NULL) {
        perror("mkdtemp");
        return 1;
    }
    (void)snprintf(pasta_csv, sizeof(pasta_csv), "%s/csv", diretorio);
    (void)snprintf(pasta_data, sizeof(pasta_data), "%s/data", diretorio);
    (void)snprintf(csv, sizeof(csv), "%s/municipio_%u.csv",
                   pasta_csv, TEST_MUNICIPIO);
    (void)snprintf(estoque, sizeof(estoque), "%s/municipio_%u.bin",
                   pasta_data, TEST_MUNICIPIO);
    if (ensure_directory(pasta_csv) < 0 || ensure_directory(pasta_data) < 0) {
        perror("ensure_directory");
        return 1;
    }
    arquivo = fopen(csv, "w");
    if (arquivo == NULL) {
        perror("fopen csv");
        return 1;
    }
    (void)fprintf(arquivo,
                  "user_id,service\n%" PRIu64 ",0\n%" PRIu64 ",1\n",
                  usuario, make_user_id(3u, 30u, TEST_MUNICIPIO));
    if (fclose(arquivo) != 0) {
        perror("fclose csv");
        return 1;
    }

    pid = iniciar_municipio(porta, csv, estoque);
    if (pid < 0 || aguardar_estado(estoque, 50u, 50u, 2u, 50) < 0) {
        fprintf(stderr, "primeira inicialização não persistiu a fila offline\n");
        return 1;
    }
    if (carregar_header(estoque, &header, registros, 8u, ops, 8u) < 0 ||
        datasus_transaction_id_municipality(ops[0].id_operacao) != TEST_MUNICIPIO ||
        datasus_transaction_id_sequence(ops[0].id_operacao) != 1u ||
        header.quantidade_registros != 2u ||
        registros[0].id_registro != 1u ||
        registros[0].id_usuario != usuario ||
        registros[0].status != 1u ||
        registros[1].id_registro != 2u ||
        registros[1].id_usuario != make_user_id(3u, 30u, TEST_MUNICIPIO) ||
        registros[1].status != 1u ||
        datasus_transaction_id_municipality(ops[1].id_operacao) != TEST_MUNICIPIO ||
        datasus_transaction_id_sequence(ops[1].id_operacao) != 2u) {
        fprintf(stderr, "registro de auditoria ou identificador único inválido\n");
        return 1;
    }

    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, &status, 0);
    pid = iniciar_municipio(porta, csv, estoque);
    if (pid < 0 || aguardar_estado(estoque, 50u, 50u, 2u, 30) < 0) {
        fprintf(stderr, "reinicialização repetiu ou perdeu a operação\n");
        return 1;
    }

    arquivo = fopen(csv, "a");
    if (arquivo == NULL) {
        perror("fopen append");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    (void)snprintf(linha, sizeof(linha), "%" PRIu64 ",va",
                   make_user_id(2u, 30u, 300u));
    (void)fputs(linha, arquivo);
    if (fclose(arquivo) != 0) {
        perror("fclose partial append");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    pausa_ms(400);
    if (carregar_header(estoque, &header, registros, 8u, ops, 8u) < 0 ||
        header.estoque_disponivel[CONSULTA] != 50 ||
        header.estoque_disponivel[VACINA] != 50 ||
        header.quantidade_pendentes != 2u || header.quantidade_registros != 2u) {
        fprintf(stderr, "linha CSV incompleta foi consumida antes do terminador\n");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    arquivo = fopen(csv, "a");
    if (arquivo == NULL) {
        perror("fopen append completion");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    {
        int escrita_com_erro = fputs("cina\n", arquivo) == EOF;
        int fechamento_com_erro = fclose(arquivo) != 0;
        if (escrita_com_erro || fechamento_com_erro) {
            perror("complete CSV line");
            (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
            return 1;
        }
    }
    if (aguardar_estado(estoque, 50u, 50u, 3u, 50) < 0) {
        fprintf(stderr, "Município não processou nova linha durante indisponibilidade do Estado\n");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    if (carregar_header(estoque, &header, registros, 8u, ops, 8u) < 0 ||
        datasus_transaction_id_sequence(ops[2].id_operacao) != 3u ||
        header.quantidade_registros != 3u ||
        registros[2].id_registro != 3u ||
        registros[2].servico != VACINA || registros[2].status != 1u) {
        fprintf(stderr, "sequência ou diário persistente da segunda operação inválido\n");
        (void)kill(pid, SIGKILL); (void)waitpid(pid, NULL, 0);
        return 1;
    }
    (void)kill(pid, SIGKILL);
    (void)waitpid(pid, &status, 0);

    /* Snapshot v7 com cota nova zero e uma reserva antiga ainda pendente:
     * o carregamento deve reconstruir o total não consumido como, no mínimo,
     * a quantidade reservada, sem liberar disponibilidade real indevida. */
    {
        char csv_limite[1024];
        char estoque_limite[1024];
        struct store_header_test antigo;
        struct service_record_test registro_antigo;
        struct operation_test operacao_antiga;
        uint32_t id_operacao;
        FILE *legado;
        pid_t pid_limite;
        uint16_t porta_limite = (uint16_t)(porta + 2u);

        (void)snprintf(csv_limite, sizeof(csv_limite),
                       "%s/municipio_%u_limite.csv", pasta_csv,
                       TEST_MUNICIPIO);
        (void)snprintf(estoque_limite, sizeof(estoque_limite),
                       "%s/municipio_%u_limite.bin", pasta_data,
                       TEST_MUNICIPIO);
        legado = fopen(csv_limite, "w");
        if (legado == NULL || fputs("user_id,service\n", legado) == EOF ||
            fclose(legado) != 0) {
            perror("criação do CSV de reserva entre ciclos");
            return 1;
        }
        if (datasus_transaction_id_make(TEST_MUNICIPIO, 1u,
                                        &id_operacao) < 0)
            return 1;
        memset(&antigo, 0, sizeof(antigo));
        antigo.marca = STORE_MAGIC;
        antigo.versao = STORE_VERSION_V7;
        antigo.estoque_disponivel[CONSULTA] = 0;
        antigo.estoque_disponivel[VACINA] = 50;
        antigo.quantidade_pendentes = 1u;
        antigo.proxima_sequencia = 2u;
        antigo.quantidade_registros = 1u;
        antigo.proximo_id_registro = 2u;
        antigo.ultimo_ciclo_repasse = 100u;
        antigo.ultima_cota_consultas = 0u;

        memset(&registro_antigo, 0, sizeof(registro_antigo));
        registro_antigo.id_registro = 1u;
        registro_antigo.id_operacao = id_operacao;
        registro_antigo.id_usuario = usuario;
        registro_antigo.instante_unix = (int64_t)time(NULL);
        registro_antigo.municipio_atendimento = TEST_MUNICIPIO;
        registro_antigo.servico = CONSULTA;
        registro_antigo.status = 1u;

        memset(&operacao_antiga, 0, sizeof(operacao_antiga));
        operacao_antiga.id_operacao = id_operacao;
        operacao_antiga.id_usuario = usuario;
        operacao_antiga.municipio_atendimento = TEST_MUNICIPIO;
        operacao_antiga.servico = CONSULTA;

        legado = fopen(estoque_limite, "wb");
        if (legado == NULL ||
            fwrite(&antigo, sizeof(antigo), 1u, legado) != 1u ||
            fwrite(&registro_antigo, sizeof(registro_antigo), 1u, legado) != 1u ||
            fwrite(&operacao_antiga, sizeof(operacao_antiga), 1u, legado) != 1u ||
            fclose(legado) != 0) {
            perror("gravação do snapshot v7 na virada mensal");
            return 1;
        }

        pid_limite = iniciar_municipio(porta_limite, csv_limite, estoque_limite);
        if (pid_limite < 0 ||
            aguardar_estado(estoque_limite, 1u, 50u, 1u, 50) < 0) {
            fprintf(stderr, "reserva pendente não foi reconciliada na virada mensal\n");
            if (pid_limite > 0) {
                (void)kill(pid_limite, SIGKILL);
                (void)waitpid(pid_limite, NULL, 0);
            }
            return 1;
        }
        if (carregar_header(estoque_limite, &header, registros, 8u,
                            ops, 8u) < 0 ||
            header.estoque_disponivel[CONSULTA] != 1 ||
            header.estoque_reservado[CONSULTA] != 1 ||
            header.quantidade_pendentes != 1u ||
            ops[0].id_operacao != id_operacao ||
            ops[0].reservado[0] != 1u) {
            fprintf(stderr, "reserva entre ciclos não permaneceu coberta pelo estoque total\n");
            (void)kill(pid_limite, SIGKILL);
            (void)waitpid(pid_limite, NULL, 0);
            return 1;
        }
        (void)kill(pid_limite, SIGKILL);
        (void)waitpid(pid_limite, &status, 0);
        (void)unlink(csv_limite);
        (void)unlink(estoque_limite);
    }

    /* Migração de um snapshot real da versão 3 para v8 sem perder estoque,
     * diário, fila pendente ou cursor do CSV. */
    {
        char csv_v3[1024];
        char estoque_v3[1024];
        struct store_header_v3_test antigo;
        struct service_record_v3_test registro_antigo;
        struct operation_v3_test operacao_antiga;
        uint32_t id_operacao_migrado;
        FILE *legado;
        pid_t pid_v3;
        uint16_t porta_v3 = (uint16_t)(porta + 1u);

        (void)snprintf(csv_v3, sizeof(csv_v3), "%s/municipio_%u_v3.csv",
                       pasta_csv, TEST_MUNICIPIO);
        (void)snprintf(estoque_v3, sizeof(estoque_v3),
                       "%s/municipio_%u_v3.bin", pasta_data, TEST_MUNICIPIO);
        legado = fopen(csv_v3, "w");
        if (legado == NULL) {
            perror("criação do CSV v3");
            return 1;
        }
        if (fclose(legado) != 0) {
            perror("fechamento do CSV v3");
            return 1;
        }

        memset(&antigo, 0, sizeof(antigo));
        antigo.marca = STORE_MAGIC;
        antigo.versao = 3u;
        antigo.consultas = 37u;
        antigo.vacinas = 42u;
        antigo.quantidade_pendentes = 1u;
        antigo.proxima_sequencia = 2u;
        antigo.quantidade_registros = 1u;
        antigo.proximo_id_registro = 2u;

        memset(&registro_antigo, 0, sizeof(registro_antigo));
        registro_antigo.id_registro = 1u;
        registro_antigo.id_operacao =
            ((uint64_t)TEST_MUNICIPIO << 51u) | UINT64_C(1);
        registro_antigo.id_usuario = usuario;
        registro_antigo.instante_unix = (int64_t)time(NULL);
        registro_antigo.municipio_atendimento = TEST_MUNICIPIO;
        registro_antigo.servico = CONSULTA;
        registro_antigo.status = 1u;

        memset(&operacao_antiga, 0, sizeof(operacao_antiga));
        operacao_antiga.id_operacao = registro_antigo.id_operacao;
        operacao_antiga.id_usuario = usuario;
        operacao_antiga.municipio_atendimento = TEST_MUNICIPIO;
        operacao_antiga.servico = CONSULTA;

        legado = fopen(estoque_v3, "wb");
        if (legado == NULL) {
            perror("criação do snapshot v3");
            return 1;
        }
        if (fwrite(&antigo, sizeof(antigo), 1u, legado) != 1u ||
            fwrite(&registro_antigo, sizeof(registro_antigo), 1u, legado) != 1u ||
            fwrite(&operacao_antiga, sizeof(operacao_antiga), 1u, legado) != 1u ||
            fclose(legado) != 0) {
            perror("gravação do snapshot v3");
            return 1;
        }

        pid_v3 = iniciar_municipio(porta_v3, csv_v3, estoque_v3);
        if (pid_v3 < 0 || aguardar_estado(estoque_v3, 37u, 42u, 1u, 50) < 0) {
            fprintf(stderr, "migração do snapshot municipal v3 não preservou o estado\n");
            return 1;
        }
        if (datasus_transaction_id_make(TEST_MUNICIPIO, 1u,
                                        &id_operacao_migrado) < 0 ||
            carregar_header(estoque_v3, &header, registros, 8u, ops, 8u) < 0 ||
            header.versao != STORE_VERSION ||
            header.ultimo_ciclo_repasse != 0u ||
            header.ultima_cota_consultas != 0u ||
            header.ultima_cota_vacinas != 0u ||
            header.quantidade_registros != 1u ||
            registros[0].id_registro != 1u ||
            registros[0].status != 1u ||
            header.quantidade_pendentes != 1u ||
            ops[0].id_operacao != id_operacao_migrado ||
            registros[0].id_operacao != id_operacao_migrado) {
            fprintf(stderr, "migração v3->v8 perdeu registros ou campos de estado\n");
            (void)kill(pid_v3, SIGKILL);
            (void)waitpid(pid_v3, NULL, 0);
            return 1;
        }
        (void)kill(pid_v3, SIGKILL);
        (void)waitpid(pid_v3, &status, 0);
        (void)unlink(csv_v3);
        (void)unlink(estoque_v3);
    }

    (void)unlink(csv);
    (void)unlink(estoque);
    (void)rmdir(pasta_csv);
    (void)rmdir(pasta_data);
    (void)rmdir(diretorio);
    puts("test_municipality_recovery: OK (diário local, fila offline, retomada, CSV incremental, reservas na virada mensal e migração v3->v8)");
    return 0;
}
