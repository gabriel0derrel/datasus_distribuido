#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-offline.XXXXXX")
FED_PID=
STATE_PID=
FIFO="$TMP/federacao.in"
FED_LOG="$TMP/federacao.log"

cleanup() {
    if [ -n "${STATE_PID:-}" ]; then
        kill -TERM "$STATE_PID" 2>/dev/null || true
        wait "$STATE_PID" 2>/dev/null || true
    fi
    if [ -n "${FED_PID:-}" ]; then
        kill -TERM "$FED_PID" 2>/dev/null || true
        wait "$FED_PID" 2>/dev/null || true
    fi
    exec 3>&- 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM

fail() {
    echo "ERRO: $*" >&2
    cat "$FED_LOG" 2>/dev/null || true
    cat "$TMP/estado31.log" 2>/dev/null || true
    exit 1
}

wait_for_text() {
    file=$1
    text=$2
    attempts=${3:-100}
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

FED_PORT=$(allocate_tcp_port)
STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/estado31/csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"
# Pessoa 4, origem Estado 30 / Município 300; atendimento no Estado 31.
USER_INTERSTATE=$(( (4 << 18) | (30 << 13) | 300 ))
printf 'user_id,service\n%s,vacina\n' "$USER_INTERSTATE" \
    > "$TMP/estado31/csv/municipio_310.csv"

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao/data" <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!
"$STATE" --id 31 --port "$STATE31_PORT" --bind 127.0.0.1 --anunciar 127.0.0.1 \
    --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/estado31/data" --csv-dir "$TMP/estado31/csv" \
    >"$TMP/estado31.log" 2>&1 &
STATE_PID=$!

wait_for_text "$TMP/estado31.log" "Federação conectada ao Estado 31" || fail "Estado 31 não conectou."
OPERATION_ID=$(( (310 << 19) | 1 ))
wait_for_text "$TMP/estado31.log" "vacina registrada para o usuário $USER_INTERSTATE" || fail "Atendimento interestadual não foi registrado."
# A dívida precisa estar persistida no Estado 31 após a confirmação RPC definitiva.
wait_for_text "$TMP/estado31.log" "operação $OPERATION_ID confirmada; saldo disponível: 49; restam 0 pendente(s)." 200 || fail "A operação interestadual não foi confirmada pelo Estado 31."
printf 'settle\n' >&3
wait_for_text "$FED_LOG" "Repasse adiado: Estado 31 tem dívida com Estado 30" || fail "Federação não adiou o repasse com origem ausente."

STATE_FILE="$TMP/estado31/data/estado_31/estado_persistente.bin"
MUNI_FILE="$TMP/estado31/data/municipios/municipio_310.bin"
[ -f "$STATE_FILE" ] && [ -f "$MUNI_FILE" ] || fail "Arquivos de persistência ausentes."
# Snapshot v4: magic[4], versão[4], int32_t dividas[64]. Índice 61 = Estado 30/vacina.
[ "$(read_u32_at_offset "$STATE_FILE" $((8 + 61 * 4)))" = 1 ] || fail "Dívida interestadual de 32 bits não foi preservada."
[ "$(read_u32_at_offset "$MUNI_FILE" 16)" = 49 ] || fail "Estoque do atendimento não foi mantido após repasse adiado."

printf 'quit\n' >&3
echo "integration_unregistered_origin: OK (repasse adiado e dívida preservada)"
