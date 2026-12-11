#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-local.XXXXXX")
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

read_u64_at_offset() {
    od -An -tu8 -j "$2" -N 8 "$1" | tr -d ' \n'
}

[ -x "$FED" ] || fail "executável da Federação ausente; execute make antes."
[ -x "$STATE" ] || fail "executável do Estado ausente; execute make antes."

# Os Estados 30 e 31 usam os Municípios globais 300–319 e portas distintas
# das primeiras faixas normalmente utilizadas em testes simples.
FED_PORT=$(allocate_tcp_port)
STATE30_PORT=$(allocate_tcp_port)
STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/fed" "$TMP/estado30/csv" "$TMP/estado31/csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"

# Pessoa 1, Estado 30, Município 300; consulta processada no Município 301.
USER_INTERNAL=$(( (1 << 18) | (30 << 13) | 300 ))
# Pessoa 2, Estado 30, Município 300; vacina processada no Estado 31, Município 310.
USER_INTERSTATE=$(( (2 << 18) | (30 << 13) | 300 ))
printf 'user_id,service\n%s,consulta\n' "$USER_INTERNAL" \
    > "$TMP/estado30/csv/municipio_301.csv"
printf 'user_id,service\n%s,vacina\n' "$USER_INTERSTATE" \
    > "$TMP/estado31/csv/municipio_310.csv"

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

wait_for_text "$TMP/estado30.log" "Estado 30 ouvindo" || fail "Estado 30 não iniciou."
wait_for_text "$TMP/estado31.log" "Estado 31 ouvindo" || fail "Estado 31 não iniciou."
wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não iniciou."
wait_for_text "$TMP/estado30.log" "Federação conectada ao Estado 30" || fail "Estado 30 não conectou à Federação."
wait_for_text "$TMP/estado31.log" "Federação conectada ao Estado 31" || fail "Estado 31 não conectou à Federação."
OP_INTERNAL=$(( (301 << 19) | 1 ))
OP_INTERSTATE=$(( (310 << 19) | 1 ))
wait_for_text "$TMP/estado30.log" "consulta registrada para o usuário $USER_INTERNAL" || fail "Atendimento intrastadual não foi registrado no Município prestador."
wait_for_text "$TMP/estado31.log" "vacina registrada para o usuário $USER_INTERSTATE" || fail "Atendimento interestadual não foi registrado no Município prestador."
"$ROOT/build/test_rpc_bad_crc" 30 301 || fail "As chamadas ONC RPC aceitaram payload com CRC32 inválido."

# O atendimento é persistido primeiro no Município e sincronizado por RPC em
# seguida. Não solicitar a liquidação antes que os dois Estados tenham
# confirmado a operação; caso contrário, o resultado dependeria da corrida
# entre o comando settle e a fila assíncrona de sincronização.
wait_for_text "$TMP/estado30.log" "operação $OP_INTERNAL confirmada; saldo disponível: 49; restam 0 pendente(s)." 200 || fail "A operação intrastadual não recebeu confirmação RPC definitiva."
wait_for_text "$TMP/estado31.log" "operação $OP_INTERSTATE confirmada; saldo disponível: 49; restam 0 pendente(s)." 200 || fail "A operação interestadual não recebeu confirmação RPC definitiva."

printf 'settle\n' >&3
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 30: 500 consultas e 499 vacinas" || fail "Cotas esperadas do Estado 30 não foram observadas."
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 31: 500 consultas e 501 vacinas" || fail "Cotas esperadas do Estado 31 não foram observadas."

# O ACK estadual confirma somente o recebimento da compensação pela Federação.
# A distribuição RPC aos dez Municípios continua de forma independente. Aguarda
# a conclusão durável em cada Estado antes de inspecionar os snapshots municipais;
# sem esta barreira, o teste pode ler a cota antiga logo após o ACK estadual.
wait_for_text "$TMP/estado30.log" \
    "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 30 não concluiu a distribuição municipal após o ACK estadual."
wait_for_text "$TMP/estado31.log" \
    "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 31 não concluiu a distribuição municipal após o ACK estadual."
[ "$(grep -Ec 'Estado 30 confirmou Município [0-9]+ no ciclo' "$TMP/estado30.log" || true)" = 10 ] || \
    fail "Estado 30 não persistiu exatamente dez confirmações municipais."
[ "$(grep -Ec 'Estado 31 confirmou Município [0-9]+ no ciclo' "$TMP/estado31.log" || true)" = 10 ] || \
    fail "Estado 31 não persistiu exatamente dez confirmações municipais."

MUNI300="$TMP/estado30/data/municipios/municipio_300.bin"
MUNI301="$TMP/estado30/data/municipios/municipio_301.bin"
MUNI310="$TMP/estado31/data/municipios/municipio_310.bin"
[ -f "$MUNI300" ] && [ -f "$MUNI301" ] && [ -f "$MUNI310" ] || fail "Arquivo de estoque não foi criado."

[ "$(read_u64_at_offset "$MUNI300" 8)" = 49 ] || fail "Estoque de consultas do Município 300 não corresponde a 49."
[ "$(read_u64_at_offset "$MUNI300" 16)" = 49 ] || fail "Estoque de vacinas do Município 300 não corresponde a 49."
[ "$(read_u64_at_offset "$MUNI301" 8)" = 51 ] || fail "Estoque de consultas do Município 301 não corresponde a 51."
[ "$(read_u64_at_offset "$MUNI301" 16)" = 50 ] || fail "Estoque de vacinas do Município 301 não corresponde a 50."
[ "$(read_u64_at_offset "$MUNI310" 8)" = 50 ] || fail "Estoque de consultas do Município 310 não corresponde a 50."
[ "$(read_u64_at_offset "$MUNI310" 16)" = 51 ] || fail "Estoque de vacinas do Município 310 não corresponde a 51."

# Confirma o encerramento controlado e recarrega os estoques persistidos.
kill -TERM "$STATE30_PID" "$STATE31_PID"
wait "$STATE30_PID" || true
wait "$STATE31_PID" || true
STATE_PIDS=""
# Mantém os mesmos CSVs: o checkpoint persistido deve impedir a repetição.

"$STATE" --id 30 --port "$STATE30_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/estado30/data" --csv-dir "$TMP/estado30/csv" \
    >"$TMP/estado30-restart.log" 2>&1 &
STATE30_RESTART_PID=$!
STATE_PIDS="$STATE_PIDS $STATE30_RESTART_PID"
"$STATE" --id 31 --port "$STATE31_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/estado31/data" --csv-dir "$TMP/estado31/csv" \
    >"$TMP/estado31-restart.log" 2>&1 &
STATE31_RESTART_PID=$!
STATE_PIDS="$STATE_PIDS $STATE31_RESTART_PID"
wait_for_text "$TMP/estado30-restart.log" "Federação conectada ao Estado 30" || fail "Estado 30 não reiniciou com os dados existentes."
wait_for_text "$TMP/estado31-restart.log" "Federação conectada ao Estado 31" || fail "Estado 31 não reiniciou com os dados existentes."
[ "$(read_u64_at_offset "$MUNI300" 8)" = 49 ] || fail "Estoque do Município 300 não persistiu após reinicialização."
[ "$(read_u64_at_offset "$MUNI301" 8)" = 51 ] || fail "Estoque do Município 301 não persistiu após reinicialização."
[ "$(read_u64_at_offset "$MUNI310" 16)" = 51 ] || fail "Estoque do Município 310 não persistiu após reinicialização."

printf 'quit\n' >&3
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." || fail "Resumo do repasse não foi registrado."
echo "integration_local: OK (atendimentos, compensações, repasse e persistência após reinicialização)"
