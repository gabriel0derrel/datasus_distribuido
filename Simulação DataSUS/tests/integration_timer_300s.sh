#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-timer-300s.XXXXXX")
RUN_ID=$(date -u +%Y%m%dT%H%M%SZ)
EVID_DIR="$ROOT/evidencias/validacao/revisao2_7_8-temporal-300s-$RUN_ID"
FED_PID=
STATE0_PID=
STATE1_PID=
FED_PORT=$(allocate_tcp_port)
STATE0_PORT=$(allocate_tcp_port)
STATE1_PORT=$(allocate_tcp_port)
FED_LOG="$TMP/federacao.log"
STATE0_LOG="$TMP/estado0.log"
STATE1_LOG="$TMP/estado1.log"

listar_processos_estado() {
    diretorio=$1
    ps -eo pid=,comm=,args= | awk -v d="$diretorio" \
        'index($0,d) && $2 == "estado" {print $1}'
}

preservar_evidencias() {
    mkdir -p "$EVID_DIR"
    for arquivo in federacao.log estado0.log estado1.log rpcinfo.txt \
                   inicio-teste.txt fim-teste.txt; do
        [ ! -f "$TMP/$arquivo" ] || cp "$TMP/$arquivo" "$EVID_DIR/$arquivo"
    done
    (
        cd "$EVID_DIR"
        find . -maxdepth 1 -type f ! -name SHA256SUMS.txt -print0 |
            sort -z | xargs -0 -r sha256sum > SHA256SUMS.txt
    )
    echo "Evidências do temporizador de 300 segundos: $EVID_DIR"
}

cleanup() {
    [ -z "${STATE0_PID:-}" ] || kill -TERM "$STATE0_PID" 2>/dev/null || true
    [ -z "${STATE1_PID:-}" ] || kill -TERM "$STATE1_PID" 2>/dev/null || true
    [ -z "${FED_PID:-}" ] || kill -TERM "$FED_PID" 2>/dev/null || true
    [ -z "${STATE0_PID:-}" ] || wait "$STATE0_PID" 2>/dev/null || true
    [ -z "${STATE1_PID:-}" ] || wait "$STATE1_PID" 2>/dev/null || true
    [ -z "${FED_PID:-}" ] || wait "$FED_PID" 2>/dev/null || true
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

# Não é enviado o comando `settle`; stdin fica em /dev/null para provar o ciclo
# disparado pelo intervalo automático de 300 segundos.
"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 300 \
    --data-dir "$TMP/federation/data" </dev/null >"$FED_LOG" 2>&1 &
FED_PID=$!

"$STATE" --id 0 --port "$STATE0_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state0/data" --csv-dir "$TMP/state0/csv" \
    >"$STATE0_LOG" 2>&1 &
STATE0_PID=$!

"$STATE" --id 1 --port "$STATE1_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state1/data" --csv-dir "$TMP/state1/csv" \
    >"$STATE1_LOG" 2>&1 &
STATE1_PID=$!

wait_for_text "$FED_LOG" "Federação ouvindo" 100 || fail "Federação não iniciou."
wait_for_text "$STATE0_LOG" "Federação conectada ao Estado 0" 300 || fail "Estado 0 não conectou."
wait_for_text "$STATE1_LOG" "Federação conectada ao Estado 1" 300 || fail "Estado 1 não conectou."
rpcinfo -p 127.0.0.1 > "$TMP/rpcinfo.txt"

# A janela começa após o registro dos dois Estados. Aguardar 360 s dá margem
# para o ciclo de 300 s concluir e para os ACKs municipais serem persistidos.
date -Is > "$TMP/inicio-teste.txt"
sleep 360
date -Is > "$TMP/fim-teste.txt"

# O log deve demonstrar início automático, não um disparo manual.
[ "$(grep -c 'Federação iniciou o ciclo persistente de repasse' "$FED_LOG" || true)" = 1 ] || \
    fail "O intervalo automático não iniciou exatamente um ciclo na janela observada."
grep -Fq "Repasse: 2 Estado(s) responderam; 2 confirmaram." "$FED_LOG" || \
    fail "O ciclo automático não recebeu as duas confirmações estaduais."

# O ACK estadual não equivale à conclusão da distribuição municipal por RPC.
# Aguarda as duas barreiras duráveis antes de verificar os vinte Municípios.
wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 0 não concluiu duravelmente a distribuição municipal do ciclo automático."
wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse" 600 || \
    fail "Estado 1 não concluiu duravelmente a distribuição municipal do ciclo automático."

[ "$(grep -c 'Repasse concluído para o Estado 0' "$FED_LOG" || true)" = 1 ] || \
    fail "Federação não concluiu exatamente um repasse para o Estado 0."
[ "$(grep -c 'Repasse concluído para o Estado 1' "$FED_LOG" || true)" = 1 ] || \
    fail "Federação não concluiu exatamente um repasse para o Estado 1."
[ "$(grep -c 'Estado 0 confirmou Município' "$STATE0_LOG" || true)" = 10 ] || \
    fail "Estado 0 não confirmou os dez Municípios."
[ "$(grep -c 'Estado 1 confirmou Município' "$STATE1_LOG" || true)" = 10 ] || \
    fail "Estado 1 não confirmou os dez Municípios."

echo "integration_timer_300s: OK (ciclo iniciado pelo temporizador de 300 s sem comando settle; dois Estados, 20 confirmações municipais e finalização persistente)"
