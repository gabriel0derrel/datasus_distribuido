#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-csv-live.XXXXXX")
FED_PID=
STATE0_PID=
STATE1_PID=
FIFO="$TMP/federacao.in"
FED_LOG="$TMP/federacao.log"
STATE0_LOG="$TMP/estado0.log"
STATE1_LOG="$TMP/estado1.log"

cleanup() {
    if [ -n "${STATE0_PID:-}" ]; then
        kill -TERM "$STATE0_PID" 2>/dev/null || true
        wait "$STATE0_PID" 2>/dev/null || true
    fi
    if [ -n "${STATE1_PID:-}" ]; then
        kill -TERM "$STATE1_PID" 2>/dev/null || true
        wait "$STATE1_PID" 2>/dev/null || true
    fi
    if [ -n "${FED_PID:-}" ]; then
        printf 'quit\n' >&3 2>/dev/null || true
        kill -TERM "$FED_PID" 2>/dev/null || true
        wait "$FED_PID" 2>/dev/null || true
    fi
    exec 3>&- 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM

fail() {
    echo "ERRO: $*" >&2
    echo "--- Federação ---" >&2
    cat "$FED_LOG" 2>/dev/null || true
    echo "--- Estado 0 ---" >&2
    cat "$STATE0_LOG" 2>/dev/null || true
    echo "--- Estado 1 ---" >&2
    cat "$STATE1_LOG" 2>/dev/null || true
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

[ -x "$FED" ] || fail "executável da Federação ausente; execute make antes."
[ -x "$STATE" ] || fail "executável do Estado ausente; execute make antes."

FED_PORT=$(allocate_tcp_port)
STATE0_PORT=$(allocate_tcp_port)
STATE1_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/usuarios"
# O arquivo nasce com apenas o cabeçalho; os atendimentos serão anexados
# depois que os Municípios estiverem ativos, como na demonstração manual.
printf 'user_id,service\n' > "$TMP/usuarios/municipio_2.csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/data" <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!
wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não iniciou."

"$STATE" --id 0 --port "$STATE0_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/data" --csv-dir "$TMP/usuarios" \
    >"$STATE0_LOG" 2>&1 &
STATE0_PID=$!
"$STATE" --id 1 --port "$STATE1_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/data" --csv-dir "$TMP/usuarios" \
    >"$STATE1_LOG" 2>&1 &
STATE1_PID=$!

wait_for_text "$STATE0_LOG" "Estado 0 ouvindo" || fail "Estado 0 não iniciou."
wait_for_text "$STATE1_LOG" "Estado 1 ouvindo" || fail "Estado 1 não iniciou."
wait_for_text "$STATE0_LOG" "Federação conectada ao Estado 0" || fail "Estado 0 não conectou."
wait_for_text "$STATE1_LOG" "Federação conectada ao Estado 1" || fail "Estado 1 não conectou."
wait_for_text "$STATE0_LOG" "Município 2 RPC" || fail "Município 2 não iniciou."

# Pessoa 3, origem Estado 0 / Município 0; consulta no Município 2.
USER_INTRASTADUAL=$(( (3 << 18) | (0 << 13) | 0 ))
# Pessoa 4, origem Estado 1 / Município 10; vacina no Município 2 do Estado 0.
USER_INTERESTADUAL=$(( (4 << 18) | (1 << 13) | 10 ))
printf '%s,0\n%s,1\n' "$USER_INTRASTADUAL" "$USER_INTERESTADUAL" \
    >> "$TMP/usuarios/municipio_2.csv"

OP_INTRASTADUAL=$(( (2 << 19) | 1 ))
OP_INTERESTADUAL=$(( (2 << 19) | 2 ))
wait_for_text "$STATE0_LOG" "consulta registrada para o usuário $USER_INTRASTADUAL" \
    || fail "Código 0 não foi interpretado como consulta após append do CSV."
wait_for_text "$STATE0_LOG" "vacina registrada para o usuário $USER_INTERESTADUAL" \
    || fail "Código 1 não foi interpretado como vacina após append do CSV."
wait_for_text "$STATE0_LOG" "operação $OP_INTRASTADUAL confirmada; saldo disponível: 49;" 250 \
    || fail "O atendimento intrastadual não recebeu confirmação definitiva."
wait_for_text "$STATE0_LOG" "operação $OP_INTERESTADUAL confirmada; saldo disponível: 49;" 250 \
    || fail "O atendimento interestadual não recebeu confirmação definitiva."

printf 'settle\n' >&3
wait_for_text "$FED_LOG" \
    "Repasse concluído para o Estado 0: 500 consultas e 501 vacinas" \
    || fail "A compensação estadual do atendimento interestadual não foi observada."
wait_for_text "$FED_LOG" \
    "Repasse concluído para o Estado 1: 500 consultas e 499 vacinas" \
    || fail "O débito interestadual não foi refletido na cota do Estado de origem."
wait_for_text "$STATE0_LOG" \
    "Estado concluiu duravelmente o ciclo de repasse" \
    || fail "Estado 0 não concluiu a distribuição municipal."
wait_for_text "$STATE1_LOG" \
    "Estado concluiu duravelmente o ciclo de repasse" \
    || fail "Estado 1 não concluiu a distribuição municipal."

MUNI0="$TMP/data/municipios/municipio_0.bin"
MUNI1="$TMP/data/municipios/municipio_1.bin"
MUNI2="$TMP/data/municipios/municipio_2.bin"
MUNI10="$TMP/data/municipios/municipio_10.bin"
[ "$(read_u32_at_offset "$MUNI0" 8)" = 49 ] || fail "Município 0 não recebeu o débito intrastadual de consulta."
[ "$(read_u32_at_offset "$MUNI1" 16)" = 50 ] || fail "Estoque de vacinas do Município 1 inesperado."
[ "$(read_u32_at_offset "$MUNI2" 8)" = 51 ] || fail "Município 2 não recebeu crédito de consulta."
[ "$(read_u32_at_offset "$MUNI2" 16)" = 51 ] || fail "Município 2 não recebeu crédito de vacina."
[ "$(read_u32_at_offset "$MUNI10" 16)" = 49 ] || fail "Município 10 não recebeu o débito interestadual de vacina."

printf 'quit\n' >&3
wait_for_text "$FED_LOG" "finalizado." 100 || fail "Federação não registrou o encerramento do ciclo."
echo "integration_csv_live_append: OK (CSV recebeu linhas após inicialização; códigos 0/1; sincronização RPC; compensações intra/interestadual)."
