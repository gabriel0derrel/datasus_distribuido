#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-state-240s.XXXXXX")
FED_PID=
STATE0_PID=
STATE1_PID=
FED_FIFO="$TMP/federacao.stdin"
FED_LOG="$TMP/federacao.log"
STATE0_LOG="$TMP/estado0.log"
STATE1_LOG="$TMP/estado1.log"
RUN_ID=$(date -u +%Y%m%dT%H%M%SZ)
EVID_DIR="$ROOT/evidencias/validacao/revisao2_7_8-temporal-240s-$RUN_ID"
FED_PORT=$(allocate_tcp_port)
STATE0_PORT=$(allocate_tcp_port)
STATE1_PORT=$(allocate_tcp_port)

preservar_evidencias() {
    mkdir -p "$EVID_DIR"
    for arquivo in federacao.log estado0.log estado1.log rpcinfo.txt \
                   ciclo-iniciado.txt estado-inativo.txt tempo-espera-segundos.txt ciclo-finalizado.txt; do
        [ ! -f "$TMP/$arquivo" ] || cp "$TMP/$arquivo" "$EVID_DIR/$arquivo"
    done
    (
        cd "$EVID_DIR"
        find . -maxdepth 1 -type f ! -name SHA256SUMS.txt -print0 |
            sort -z | xargs -0 -r sha256sum > SHA256SUMS.txt
    )
    echo "Evidências do prazo de 240 segundos: $EVID_DIR"
}

listar_processos_estado() {
    diretorio=$1
    ps -eo pid=,comm=,args= | awk -v d="$diretorio" \
        'index($0,d) && $2 == "estado" {print $1}'
}

cleanup() {
    # Primeiro solicita encerramento aos coordenadores ainda ativos.
    [ -z "${STATE0_PID:-}" ] || kill -TERM "$STATE0_PID" 2>/dev/null || true
    [ -z "${STATE1_PID:-}" ] || kill -TERM "$STATE1_PID" 2>/dev/null || true
    [ -z "${FED_PID:-}" ] || kill -TERM "$FED_PID" 2>/dev/null || true
    [ -z "${STATE0_PID:-}" ] || wait "$STATE0_PID" 2>/dev/null || true
    [ -z "${STATE1_PID:-}" ] || wait "$STATE1_PID" 2>/dev/null || true
    [ -z "${FED_PID:-}" ] || wait "$FED_PID" 2>/dev/null || true

    # O teste derruba um coordenador com SIGKILL; seus dez Municípios podem
    # sobreviver e ser reutilizados. A limpeza final é limitada aos diretórios
    # exclusivos deste teste e encerra todos os processos que os referenciam.
    for diretorio in "$TMP/state0/data" "$TMP/state1/data"; do
        pids=$(listar_processos_estado "$diretorio")
        for pid in $pids; do kill -TERM "$pid" 2>/dev/null || true; done
    done
    sleep 1
    for diretorio in "$TMP/state0/data" "$TMP/state1/data"; do
        pids=$(listar_processos_estado "$diretorio")
        for pid in $pids; do kill -KILL "$pid" 2>/dev/null || true; done
    done
    preservar_evidencias
    exec 3>&- 2>/dev/null || true
    rm -rf "$TMP"
}

trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

fail() {
    echo "ERRO: $*" >&2
    echo "===== FEDERACAO =====" >&2
    cat "$FED_LOG" 2>/dev/null || true
    echo "===== ESTADO 0 =====" >&2
    cat "$STATE0_LOG" 2>/dev/null || true
    echo "===== ESTADO 1 =====" >&2
    cat "$STATE1_LOG" 2>/dev/null || true
    exit 1
}

mkdir -p "$TMP/federation/data" "$TMP/state0/csv" "$TMP/state1/csv"
for id in $(seq 0 9); do
    printf 'user_id,service\n' > "$TMP/state0/csv/municipio_${id}.csv"
done
for id in $(seq 10 19); do
    printf 'user_id,service\n' > "$TMP/state1/csv/municipio_${id}.csv"
done
mkfifo "$FED_FIFO"
exec 3<>"$FED_FIFO"

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federation/data" <"$FED_FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!

"$STATE" --id 0 --port "$STATE0_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state0/data" --csv-dir "$TMP/state0/csv" \
    >"$STATE0_LOG" 2>&1 &
STATE0_PID=$!

"$STATE" --id 1 --port "$STATE1_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state1/data" --csv-dir "$TMP/state1/csv" \
    >>"$STATE1_LOG" 2>&1 &
STATE1_PID=$!

wait_for_text "$FED_LOG" "Federação ouvindo" 100 || fail "Federação não iniciou."
wait_for_text "$STATE0_LOG" "Federação conectada ao Estado 0" 300 || fail "Estado 0 não conectou."
wait_for_text "$STATE1_LOG" "Federação conectada ao Estado 1" 300 || fail "Estado 1 não conectou."
rpcinfo -p 127.0.0.1 > "$TMP/rpcinfo.txt"

# Derruba somente o processo coordenador do Estado 1. Os dez Municípios
# continuam vivos, preservando o estado necessário ao retorno do coordenador.
kill -KILL "$STATE1_PID" 2>/dev/null || true
wait "$STATE1_PID" 2>/dev/null || true
STATE1_PID=

# Registrar o instante antes de pedir o ciclo: a medição é um limite inferior
# conservador para o deadline absoluto de 240 s criado pela Federação.
INICIO_EPOCH=$(date +%s)
printf '%s\n' "$(date -Is)" > "$TMP/ciclo-iniciado.txt"
printf 'settle\n' >&3
wait_for_text "$FED_LOG" "Federação iniciou o ciclo persistente de repasse" 100 || \
    fail "Federação não iniciou o ciclo após o comando settle."

# O prazo é contado a partir do início do ciclo; exige-se a transição real
# para inativo após 240 segundos, não apenas um sleep sem observar o estado.
wait_for_text "$FED_LOG" \
    "Estado 1 marcado inativo neste ciclo após o prazo de 4 minutos" 2700 || \
    fail "Estado 1 não foi marcado inativo após o prazo persistido de quatro minutos."
FIM_EPOCH=$(date +%s)
ELAPSED=$((FIM_EPOCH - INICIO_EPOCH))
printf '%s\n' "$(date -Is)" > "$TMP/estado-inativo.txt"
printf '%s\n' "$ELAPSED" > "$TMP/tempo-espera-segundos.txt"
[ "$ELAPSED" -ge 240 ] || fail "A inatividade ocorreu antes de 240 segundos (observado: ${ELAPSED}s)."

# Reinicia o Estado na mesma porta e com o mesmo diretório persistente. O
# coordenador deve reaproveitar os Municípios sobreviventes e retomar a etapa.
# Os filhos municipais sobreviventes herdaram o descritor do log original;
# por isso a primeira abertura também usa O_APPEND, evitando que seus registros
# sobrescrevam mensagens do coordenador reiniciado.
STATE1_LOG_LINES_BEFORE_RESTART=$(wc -l < "$STATE1_LOG" | tr -d ' ')
"$STATE" --id 1 --port "$STATE1_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state1/data" --csv-dir "$TMP/state1/csv" \
    >>"$STATE1_LOG" 2>&1 &
STATE1_PID=$!

wait_for_text_after_line "$STATE1_LOG" "Federação conectada ao Estado 1" \
    "$STATE1_LOG_LINES_BEFORE_RESTART" 300 || \
    fail "Estado 1 reiniciado não concluiu um novo handshake com a Federação."
wait_for_text "$FED_LOG" "Estado 1 retornou; retomando a etapa persistida do ciclo" 300 || \
    fail "Federação não registrou o retorno nem retomou a etapa persistida."
wait_for_text "$FED_LOG" "finalizado." 300 || \
    fail "Federação não finalizou o ciclo depois do retorno do Estado 1."

# O ACK Estado→Federação encerra somente a etapa de compensação estadual.
# A distribuição das dez cotas por RPC continua no laço do Estado e pode
# terminar alguns instantes depois da mensagem "finalizado." da Federação.
# Aguarda-se a conclusão durável independente de ambos os Estados antes de
# contar confirmações ou encerrar o teste; os critérios de dez confirmações
# exatas abaixo permanecem obrigatórios.
wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 0 não concluiu duravelmente a distribuição municipal após o ACK da Federação."
wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 1 não concluiu duravelmente a distribuição municipal após o ACK da Federação."

[ "$(grep -c 'Federação persistiu o corte de dívidas do Estado 0' "$FED_LOG" || true)" = 1 ] || \
    fail "O relatório do Estado 0 não foi persistido exatamente uma vez."
[ "$(grep -c 'Federação persistiu o corte de dívidas do Estado 1' "$FED_LOG" || true)" = 1 ] || \
    fail "O relatório do Estado 1 não foi persistido exatamente uma vez."
[ "$(grep -c 'Estado 0 confirmou Município' "$STATE0_LOG" || true)" = 10 ] || \
    fail "Estado 0 não concluiu exatamente dez confirmações municipais."
[ "$(grep -c 'Estado 1 confirmou Município' "$STATE1_LOG" || true)" = 10 ] || \
    fail "Estado 1 não concluiu exatamente dez confirmações municipais."

printf '%s\n' "$(date -Is)" > "$TMP/ciclo-finalizado.txt"
echo "integration_state_240s_recovery: OK (Estado 1 permaneceu indisponível por ${ELAPSED}s (mínimo 240); deadline persistido, retorno, retomada sem duplicar relatórios e confirmação dos 20 Municípios)"
echo "Evidências preservadas em: $EVID_DIR"
