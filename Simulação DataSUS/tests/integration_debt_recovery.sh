#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-debt-recovery.XXXXXX")
FED_PID=
STATE_PIDS=
FIFO="$TMP/federacao.in"
FED_LOG="$TMP/federacao.log"

cleanup() {
    if [ -n "${STATE_PIDS:-}" ]; then
        for pid in $STATE_PIDS; do kill -TERM "$pid" 2>/dev/null || true; done
        for pid in $STATE_PIDS; do wait "$pid" 2>/dev/null || true; done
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
    echo "--- Estado 30 ---" >&2
    cat "$TMP/estado30.log" 2>/dev/null || true
    echo "--- Estado 31 ---" >&2
    cat "$TMP/estado31.log" 2>/dev/null || true
    exit 1
}

wait_for_text() {
    file=$1
    text=$2
    attempts=${3:-300}
    count=0
    while [ "$count" -lt "$attempts" ]; do
        if grep -Fq "$text" "$file" 2>/dev/null; then return 0; fi
        count=$((count + 1))
        sleep 0.1
    done
    return 1
}

wait_for_count() {
    file=$1
    pattern=$2
    expected=$3
    attempts=${4:-2400}
    count=0
    while [ "$count" -lt "$attempts" ]; do
        actual=$(grep -Ec "$pattern" "$file" 2>/dev/null || true)
        [ "$actual" -ge "$expected" ] && return 0
        count=$((count + 1))
        sleep 0.1
    done
    return 1
}

read_u32_at_offset() {
    od -An -tu4 -j "$2" -N 4 "$1" | tr -d ' \n'
}

FED_PORT=$(allocate_tcp_port)
STATE30_PORT=$(allocate_tcp_port)
STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/estado30/csv" "$TMP/estado31/csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"

# 256 consultas realizadas no Estado 31 para usuários do Estado 30/Município 300.
proxima_pessoa=1
municipio=310
while [ "$municipio" -le 315 ]; do
    arquivo="$TMP/estado31/csv/municipio_${municipio}.csv"
    printf 'user_id,service\n' > "$arquivo"
    if [ "$municipio" -le 314 ]; then quantidade=43; else quantidade=41; fi
    linha=0
    while [ "$linha" -lt "$quantidade" ]; do
        user_id=$(( (proxima_pessoa << 18) | (30 << 13) | 300 ))
        printf '%s,0\n' "$user_id" >> "$arquivo"
        proxima_pessoa=$((proxima_pessoa + 1))
        linha=$((linha + 1))
    done
    municipio=$((municipio + 1))
done

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao/data" <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!

"$STATE" --id 30 --port "$STATE30_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/estado30/data" --csv-dir "$TMP/estado30/csv" \
    >"$TMP/estado30.log" 2>&1 &
STATE30_PID=$!
STATE_PIDS="$STATE30_PID"

"$STATE" --id 31 --port "$STATE31_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/estado31/data" --csv-dir "$TMP/estado31/csv" \
    >"$TMP/estado31.log" 2>&1 &
STATE31_PID=$!
STATE_PIDS="$STATE_PIDS $STATE31_PID"

wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não iniciou."
wait_for_text "$TMP/estado30.log" "Federação conectada ao Estado 30" || fail "Estado 30 não conectou à Federação."
wait_for_text "$TMP/estado31.log" "Federação conectada ao Estado 31" || fail "Estado 31 não conectou à Federação."
wait_for_count "$TMP/estado31.log" 'consulta registrada para o usuário' 256 || \
    fail "Estado 31 não registrou os 256 atendimentos."
wait_for_count "$TMP/estado31.log" 'operação [0-9]+ confirmada;' 256 || \
    fail "Estado 31 não confirmou os 256 atendimentos."

STATE31_FILE="$TMP/estado31/data/estado_31/estado_persistente.bin"
[ -f "$STATE31_FILE" ] || fail "Snapshot do Estado 31 não foi criado."
[ "$(read_u32_at_offset "$STATE31_FILE" $((8 + 60 * 4)))" = 256 ] || \
    fail "Estado 31 não persistiu 256 dívidas de consultas contra o Estado 30."

# A Federação deve consolidar as 256 dívidas e encaminhar o débito global ao Município 300.
printf 'settle\n' >&3
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 30: 244 consultas e 500 vacinas" 300 || \
    fail "Compensação do Estado 30 não refletiu as 256 consultas devidas."
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 31: 756 consultas e 500 vacinas" 300 || \
    fail "Compensação do Estado 31 não refletiu os 256 créditos municipais."
wait_for_text "$TMP/estado30.log" "concluiu duravelmente o ciclo de repasse" 300 || \
    fail "Estado 30 não concluiu sua distribuição municipal."
wait_for_text "$TMP/estado31.log" "concluiu duravelmente o ciclo de repasse" 300 || \
    fail "Estado 31 não concluiu sua distribuição municipal."
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." 300 || \
    fail "Federação não recebeu os dois ACKs estaduais."

# O débito não é descartado: Município 300 zera o disponível e mantém 206 de obrigação.
MUNI300="$TMP/estado30/data/municipios/municipio_300.bin"
[ -f "$MUNI300" ] || fail "Snapshot do Município devedor 300 não existe."
[ "$(read_u32_at_offset "$MUNI300" 8)" = 0 ] || fail "Município 300 deveria ficar sem consultas disponíveis após o débito 256."
[ "$(read_u32_at_offset "$MUNI300" 112)" = 206 ] || fail "Município 300 não preservou as 206 consultas de obrigação pendente."

# Os seis Municípios prestadores recebem seus créditos; os quatro sem movimento mantêm 50.
municipio=310
while [ "$municipio" -le 314 ]; do
    arquivo="$TMP/estado31/data/municipios/municipio_${municipio}.bin"
    [ "$(read_u32_at_offset "$arquivo" 8)" = 93 ] || fail "Município $municipio não recebeu suas 43 consultas de crédito."
    [ "$(read_u32_at_offset "$arquivo" 40)" = 0 ] || fail "Município $municipio terminou com pendências."
    municipio=$((municipio + 1))
done
arquivo="$TMP/estado31/data/municipios/municipio_315.bin"
[ "$(read_u32_at_offset "$arquivo" 8)" = 91 ] || fail "Município 315 não recebeu suas 41 consultas de crédito."
[ "$(read_u32_at_offset "$arquivo" 40)" = 0 ] || fail "Município 315 terminou com pendências."

# O corte do Estado credor é concluído: o vetor vivo de dívidas volta a zero.
[ "$(read_u32_at_offset "$STATE31_FILE" $((8 + 60 * 4)))" = 0 ] || \
    fail "Dívida do Estado 31 permaneceu no acumulador após ciclo concluído."

echo "integration_debt_recovery: OK (256 dívidas int32 consolidadas; cotas 244/756; obrigação municipal 206 preservada; ACKs e conclusão do ciclo)"
