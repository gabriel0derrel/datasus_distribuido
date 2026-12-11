#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-state-recovery.XXXXXX")
STATE_PID=
MUNI_PIDS=
STATE_PORT=$(allocate_tcp_port)
FED_PORT=$(allocate_tcp_port)
MUNI_ID=301
MUNI_FILE="$TMP/data/municipios/municipio_${MUNI_ID}.bin"
CSV_FILE="$TMP/csv/municipio_${MUNI_ID}.csv"
STATE_LOG="$TMP/estado.log"
FAILED=0

cleanup() {
    if [ -n "${STATE_PID:-}" ]; then
        kill -TERM "$STATE_PID" 2>/dev/null || true
        wait "$STATE_PID" 2>/dev/null || true
        STATE_PID=
    fi
    for pid in $MUNI_PIDS; do
        kill -TERM "$pid" 2>/dev/null || true
    done
    sleep 0.2
    for pid in $MUNI_PIDS; do
        kill -KILL "$pid" 2>/dev/null || true
    done
    if [ "$FAILED" -eq 1 ]; then
        echo "EVIDÊNCIAS DE FALHA PRESERVADAS EM: $TMP" >&2
    else
        rm -rf "$TMP"
    fi
}
trap cleanup EXIT HUP INT TERM

fail() {
    FAILED=1
    echo "ERRO: $*" >&2
    echo "========== LOG DO ESTADO ==========" >&2
    cat "$STATE_LOG" 2>/dev/null || true
    echo "========== PIDs MUNICIPAIS ORIGINAIS ==========" >&2
    for pid in ${MUNI_PIDS_ORIGINAIS:-}; do
        ps -o pid=,ppid=,stat=,args= -p "$pid" 2>/dev/null || true
    done
    if [ -n "${STATE_PID:-}" ]; then
        echo "========== FILHOS DO ESTADO REINICIADO ==========" >&2
        ps --ppid "$STATE_PID" -o pid=,ppid=,stat=,args= 2>/dev/null || true
    fi
    exit 1
}

wait_for_text() {
    file=$1
    text=$2
    attempts=${3:-150}
    count=0
    while [ "$count" -lt "$attempts" ]; do
        if grep -Fq "$text" "$file" 2>/dev/null; then return 0; fi
        count=$((count + 1))
        sleep 0.1
    done
    return 1
}

read_u32_at_offset() {
    od -An -tu4 -j "$2" -N 4 "$1" | tr -d ' \n'
}

mkdir -p "$TMP/csv"
printf 'user_id,service\n' > "$CSV_FILE"
# O log é truncado uma vez e aberto em append desde o primeiro processo.
# Os Municípios sobrevivem ao coordenador e herdam este descritor; sem O_APPEND,
# suas escritas após a reinicialização podem sobrescrever as novas mensagens.
: > "$STATE_LOG"
"$STATE" --id 30 --port "$STATE_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/data" --csv-dir "$TMP/csv" \
    >>"$STATE_LOG" 2>&1 &
STATE_PID=$!
wait_for_text "$STATE_LOG" "Estado 30 ouvindo" || fail "Estado inicial não iniciou."
MUNI_PIDS=$(ps --ppid "$STATE_PID" -o pid= | tr '\n' ' ')
MUNI_PIDS_ORIGINAIS=$MUNI_PIDS
MUNI_PID_COUNT=$(printf '%s\n' $MUNI_PIDS_ORIGINAIS | awk 'NF { n++ } END { print n + 0 }')
[ "$MUNI_PID_COUNT" -eq 10 ] || fail "Estado inicial criou $MUNI_PID_COUNT processos municipais; eram esperados dez."

# Derruba somente o processo Coordenador. Os dez processos municipais devem
# continuar vivos, mantendo suas filas e esperando a reconexão do Estado.
kill -KILL "$STATE_PID"
wait "$STATE_PID" 2>/dev/null || true
STATE_PID=

USER_ID=$(( (99 << 18) | (30 << 13) | 300 ))
OPERATION_ID=$(( (MUNI_ID << 19) | 1 ))
printf 'user_id,service\n%s,consulta\n' "$USER_ID" > "$CSV_FILE"
# O Município 301 mantém a unidade reservada enquanto o coordenador está fora.
wait_for_text "$STATE_LOG" "consulta registrada para o usuário $USER_ID" || fail "Município não registrou a solicitação durante a indisponibilidade do Estado."
wait_for_text "$STATE_LOG" "Estado indisponível via ONC RPC; operação $OPERATION_ID mantida na fila." || fail "A solicitação não permaneceu pendente sem o Estado."
[ -f "$MUNI_FILE" ] || fail "Arquivo persistente municipal não foi criado."
[ "$(read_u32_at_offset "$MUNI_FILE" 8)" = 50 ] || fail "O estoque disponível foi decrementado antes da confirmação definitiva."
[ "$(read_u32_at_offset "$MUNI_FILE" 40)" = 1 ] || fail "Operação não foi mantida na fila local."

# Reinicia o Coordenador com o mesmo diretório. A verificação de reutilização
# é feita pela identidade dos processos, não por uma linha de stdout que pode
# concorrer com os logs dos dez Municípios sobreviventes.
STATE_LOG_LINES_BEFORE_RESTART=$(wc -l < "$STATE_LOG" | tr -d ' ')
"$STATE" --id 30 --port "$STATE_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/data" --csv-dir "$TMP/csv" \
    >>"$STATE_LOG" 2>&1 &
STATE_PID=$!
wait_for_text_after_line "$STATE_LOG" "Estado 30 ouvindo" \
    "$STATE_LOG_LINES_BEFORE_RESTART" || fail "Estado reiniciado não concluiu a inicialização."

# Todos os dez PIDs originais devem continuar vivos e o coordenador reiniciado
# não deve ter criado nenhum filho novo. Juntas, as duas condições comprovam
# que as dez portas foram reutilizadas pelos processos municipais sobreviventes.
NOVOS_MUNICIPIOS=$(ps --ppid "$STATE_PID" -o pid= | tr '\n' ' ')
MUNI_PIDS="$MUNI_PIDS $NOVOS_MUNICIPIOS"
[ -z "$(printf '%s' "$NOVOS_MUNICIPIOS" | tr -d '[:space:]')" ] || \
    fail "Estado reiniciado criou novos processos municipais; PIDs novos: $NOVOS_MUNICIPIOS"
for pid in $MUNI_PIDS_ORIGINAIS; do
    estado_pid=$(ps -o stat= -p "$pid" 2>/dev/null | tr -d '[:space:]')
    case "$estado_pid" in
        ''|Z*|*Z*) fail "Processo municipal original PID $pid não sobreviveu à queda do Estado." ;;
    esac
done
wait_for_text "$STATE_LOG" "operação $OPERATION_ID confirmada; saldo disponível: 49; restam 0 pendente(s)." || fail "A fila pendente não recebeu confirmação definitiva após a recuperação."
[ "$(read_u32_at_offset "$MUNI_FILE" 8)" = 49 ] || fail "A retomada repetiu o CSV e consumiu estoque novamente."
[ "$(read_u32_at_offset "$MUNI_FILE" 40)" = 0 ] || fail "A fila local não foi confirmada como sincronizada."

# Reenvia duas vezes a mesma operação válida. A segunda chamada deve ser
# confirmada sem alterar novamente a tabela de compensações ou o snapshot.
"$ROOT/build/test_rpc_idempotency" 30 309 \
    "$TMP/data/estado_30/estado_persistente.bin" || fail "O Estado duplicou ou recusou uma retransmissão idempotente."

echo "integration_state_recovery: OK (Municípios sobreviveram à queda do Estado, atenderam offline, sincronizaram após reconexão e deduplicaram retransmissão)"
