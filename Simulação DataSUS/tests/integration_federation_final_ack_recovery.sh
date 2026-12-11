#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-fed-final-ack.XXXXXX")
FED_PID=
STATE30_PID=
STATE31_PID=
MUNI_PIDS=
FIFO="$TMP/federacao.in"
FED_LOG="$TMP/federacao.log"

capture_children() { ps --ppid "$1" -o pid= 2>/dev/null | tr '\n' ' '; }
cleanup() {
    for pid in ${MUNI_PIDS:-}; do kill -TERM "$pid" 2>/dev/null || true; done
    for pid in ${STATE30_PID:-} ${STATE31_PID:-}; do
        [ -n "$pid" ] || continue; kill -TERM "$pid" 2>/dev/null || true
    done
    [ -z "${STATE30_PID:-}" ] || wait "$STATE30_PID" 2>/dev/null || true
    [ -z "${STATE31_PID:-}" ] || wait "$STATE31_PID" 2>/dev/null || true
    if [ -n "${FED_PID:-}" ]; then kill -TERM "$FED_PID" 2>/dev/null || true; wait "$FED_PID" 2>/dev/null || true; fi
    for pid in ${MUNI_PIDS:-}; do kill -KILL "$pid" 2>/dev/null || true; done
    exec 3>&- 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM
fail() {
    echo "ERRO: $*" >&2
    cat "$FED_LOG" 2>/dev/null || true
    cat "$TMP/estado30.log" 2>/dev/null || true
    cat "$TMP/estado31.log" 2>/dev/null || true
    exit 1
}
wait_for_text() {
    file=$1; text=$2; attempts=${3:-500}; count=0
    while [ "$count" -lt "$attempts" ]; do
        if grep -Fq "$text" "$file" 2>/dev/null; then return 0; fi
        count=$((count + 1)); sleep 0.1
    done
    return 1
}

FED_PORT=$(allocate_tcp_port); STATE30_PORT=$(allocate_tcp_port); STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/federacao/data" "$TMP/state30/csv" "$TMP/state31/csv"
mkfifo "$FIFO"; exec 3<>"$FIFO"
DATASUS_TEST_PAUSE_AFTER_STATE_ACKS=2 "$FED" --bind 127.0.0.1 \
    --port "$FED_PORT" --interval-seconds 0 --data-dir "$TMP/federacao/data" \
    <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!
"$STATE" --id 30 --port "$STATE30_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state30/data" --csv-dir "$TMP/state30/csv" \
    >"$TMP/estado30.log" 2>&1 &
STATE30_PID=$!
"$STATE" --id 31 --port "$STATE31_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state31/data" --csv-dir "$TMP/state31/csv" \
    >"$TMP/estado31.log" 2>&1 &
STATE31_PID=$!
wait_for_text "$TMP/estado30.log" "Estado 30 ouvindo" || fail "Estado 30 não iniciou."
wait_for_text "$TMP/estado31.log" "Estado 31 ouvindo" || fail "Estado 31 não iniciou."
MUNI_PIDS="$(capture_children "$STATE30_PID") $(capture_children "$STATE31_PID")"
wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não iniciou."
wait_for_text "$TMP/estado30.log" "Federação conectada ao Estado 30" || fail "Estado 30 não conectou."
wait_for_text "$TMP/estado31.log" "Federação conectada ao Estado 31" || fail "Estado 31 não conectou."
printf 'settle\n' >&3
wait_for_text "$FED_LOG" "Ponto de pausa de teste atingido: DATASUS_TEST_PAUSE_AFTER_STATE_ACKS=2." || \
    fail "Federação não chegou ao ponto após os dois ACKs estaduais."

# Os dois Estados já confirmaram e persistiram o ciclo. A Federação cai antes
# de gravar a transição final do diário para inativo.
kill -KILL "$FED_PID" 2>/dev/null || true
wait "$FED_PID" 2>/dev/null || true
FED_PID=

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao/data" <"$FIFO" >>"$FED_LOG" 2>&1 &
FED_PID=$!
wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não reiniciou com o diário existente."
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." 600 || \
    fail "Federação não finalizou o ciclo já confirmado após reinicialização."

# O ciclo já estava confirmado por todos os Estados; o restart não pode aplicar
# cotas novamente nem criar um identificador de ciclo novo.
count=$(grep -c 'Repasse concluído para o Estado' "$FED_LOG" || true)
[ "$count" = 2 ] || fail "Federação repetiu a distribuição após recuperar a confirmação final (linhas=$count)."

echo "integration_federation_final_ack_recovery: OK (Federação caiu após os ACKs dos dois Estados; diário retomado e finalizado sem novo repasse)"
