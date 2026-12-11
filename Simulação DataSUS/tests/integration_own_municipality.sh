#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-own-municipality.XXXXXX")
FED_PID=
STATE_PID=
FIFO="$TMP/federacao.in"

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
    echo '--- Federação ---' >&2
    cat "$TMP/federacao.log" 2>/dev/null || true
    echo '--- Estado ---' >&2
    cat "$TMP/estado.log" 2>/dev/null || true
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

[ -x "$FED" ] || fail 'executável da Federação ausente.'
[ -x "$STATE" ] || fail 'executável do Estado ausente.'
command -v rpcinfo >/dev/null 2>&1 || fail 'rpcinfo ausente; instale rpcbind e rpcsvc-proto.'
rpcinfo -p 127.0.0.1 >/dev/null 2>&1 || fail 'rpcbind não está ativo.'

STATE_ID=29
MUNICIPALITY_ID=290
FED_PORT=$(allocate_tcp_port)
STATE_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/federacao" "$TMP/csv"
USER_OWN=$(( (77 << 18) | (STATE_ID << 13) | MUNICIPALITY_ID ))
printf 'user_id,service\n%s,consulta\n' "$USER_OWN" > "$TMP/csv/municipio_${MUNICIPALITY_ID}.csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao" <"$FIFO" >"$TMP/federacao.log" 2>&1 &
FED_PID=$!
"$STATE" --id "$STATE_ID" --port "$STATE_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/data" --csv-dir "$TMP/csv" \
    >"$TMP/estado.log" 2>&1 &
STATE_PID=$!

wait_for_text "$TMP/federacao.log" 'Federação ouvindo' || fail 'Federação não iniciou.'
wait_for_text "$TMP/estado.log" 'Estado 29 ouvindo' || fail 'Estado não iniciou.'
# Mesmo para usuário do próprio Município, toda solicitação recebe ID
# transacional, reserva persistida e confirmação definitiva do Estado. O
# Estado não deve criar dívida intraestadual artificial nesse caso.
wait_for_text "$TMP/estado.log" 'consulta registrada para o usuário' || fail 'CSV do próprio Município não foi consumido.'
wait_for_text "$TMP/estado.log" 'reserva pendente' || fail 'atendimento próprio não criou reserva transacional.'
wait_for_text "$TMP/estado.log" 'operação ' || fail 'Estado não processou a transação do próprio Município.'
wait_for_text "$TMP/estado.log" 'confirmada; saldo disponível: 49' || \
    fail 'atendimento próprio não foi confirmado nem decrementou exatamente uma consulta.'

MUNICIPALITY_FILE="$TMP/data/municipios/municipio_290.bin"
[ -f "$MUNICIPALITY_FILE" ] || fail 'snapshot do Município não existe.'
[ "$(read_u32_at_offset "$MUNICIPALITY_FILE" 8)" = 49 ] || \
    fail 'snapshot não persistiu o consumo transacional de uma consulta própria.'

"$ROOT/build/test_rpc_idempotency" 29 291 \
    "$TMP/data/estado_29/estado_persistente.bin" || \
    fail 'ACK pendente/consulta/resultado/idempotência RPC falhou.'
"$ROOT/build/test_rpc_bad_crc" 29 290 || \
    fail 'endpoint RPC aceitou CRC inválido ou não respondeu com integridade.'

echo 'integration_own_municipality: OK (ID transacional e confirmação definitiva para atendimento próprio; sem dívida artificial; CRC e idempotência)'
