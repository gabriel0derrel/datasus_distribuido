#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-repass-lost-ack.XXXXXX")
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
        [ -n "$pid" ] || continue
        kill -TERM "$pid" 2>/dev/null || true
    done
    [ -z "${STATE30_PID:-}" ] || wait "$STATE30_PID" 2>/dev/null || true
    [ -z "${STATE31_PID:-}" ] || wait "$STATE31_PID" 2>/dev/null || true
    if [ -n "${FED_PID:-}" ]; then
        kill -TERM "$FED_PID" 2>/dev/null || true
        wait "$FED_PID" 2>/dev/null || true
    fi
    for pid in ${MUNI_PIDS:-}; do kill -KILL "$pid" 2>/dev/null || true; done
    exec 3>&- 2>/dev/null || true
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM

fail() {
    echo "ERRO: $*" >&2
    echo "--- Federação ---" >&2; cat "$FED_LOG" 2>/dev/null || true
    echo "--- Estado 30 ---" >&2; cat "$TMP/estado30.log" 2>/dev/null || true
    echo "--- Estado 31 ---" >&2; cat "$TMP/estado31.log" 2>/dev/null || true
    exit 1
}
wait_for_text() {
    file=$1; text=$2; attempts=${3:-600}; count=0
    while [ "$count" -lt "$attempts" ]; do
        if grep -Fq "$text" "$file" 2>/dev/null; then return 0; fi
        count=$((count + 1)); sleep 0.1
    done
    return 1
}
read_u64() { od -An -tu8 -j "$2" -N 8 "$1" | tr -d ' \n'; }
read_u32() { od -An -tu4 -j "$2" -N 4 "$1" | tr -d ' \n'; }

FED_PORT=$(allocate_tcp_port)
STATE30_PORT=$(allocate_tcp_port)
STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/federacao/data" "$TMP/state30/csv" "$TMP/state31/csv"
mkfifo "$FIFO"
exec 3<>"$FIFO"

"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao/data" <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!
DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_RPC_BEFORE_ACK=5 \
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
MUNI30_PIDS="$(capture_children "$STATE30_PID")"
MUNI31_PIDS="$(capture_children "$STATE31_PID")"
MUNI_PIDS="$MUNI30_PIDS $MUNI31_PIDS"

MUNI30_COUNT=0
for pid in $MUNI30_PIDS; do
    MUNI30_COUNT=$((MUNI30_COUNT + 1))
done
[ "$MUNI30_COUNT" -eq 10 ] || fail "Estado 30 não iniciou exatamente dez Municípios."

MUNI31_COUNT=0
for pid in $MUNI31_PIDS; do
    MUNI31_COUNT=$((MUNI31_COUNT + 1))
done
[ "$MUNI31_COUNT" -eq 10 ] || fail "Estado 31 não iniciou exatamente dez Municípios."
wait_for_text "$FED_LOG" "Federação ouvindo" || fail "Federação não iniciou."
wait_for_text "$TMP/estado30.log" "Federação conectada ao Estado 30" || fail "Estado 30 não conectou."
wait_for_text "$TMP/estado31.log" "Federação conectada ao Estado 31" || fail "Estado 31 não conectou."
printf 'settle\n' >&3
wait_for_text "$TMP/estado30.log" \
    "Ponto de pausa de teste atingido: DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_RPC_BEFORE_ACK=5." || \
    fail "Estado 30 não pausou depois da quinta cota persistida no Município e antes do ACK municipal."
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." 600 || \
    fail "Federação não encerrou após os ACKs estaduais, independentemente dos ACKs municipais."

# A Federação já recebeu os ACKs estaduais e encerrou seu ciclo. O Município
# 304 aplicou a cota, mas o Estado ainda não persistiu o ACK municipal. O
# reinício deve repetir o RPC e receber a confirmação idempotente.
STATE30_OLD_PID=$STATE30_PID
kill -KILL "$STATE30_PID" 2>/dev/null || true
wait "$STATE30_PID" 2>/dev/null || true
STATE30_PID=
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 31" 600 || \
    fail "Federação não registrou o ACK estadual do Estado 31."

"$STATE" --id 30 --port "$STATE30_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state30/data" --csv-dir "$TMP/state30/csv" \
    >>"$TMP/estado30.log" 2>&1 &
STATE30_PID=$!
wait_for_text "$TMP/estado30.log" "concluiu duravelmente o ciclo de repasse" 1200 || \
    fail "Estado 30 não completou o plano recuperado."
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." 600 || \
    fail "Federação não concluiu o ciclo recuperado."
# O ACK estadual é independente dos ACKs municipais. Esperar o Estado 31
# concluir duravelmente sua distribuição antes de verificar seus snapshots.
wait_for_text "$TMP/estado31.log" "concluiu duravelmente o ciclo de repasse" 1200 || \
    fail "Estado 31 não concluiu duravelmente a distribuição dos dez Municípios."

  # Confirmar a queda do coordenador antigo e a continuidade do novo.
  if kill -0 "$STATE30_OLD_PID" 2>/dev/null; then
      fail "O coordenador antigo do Estado 30 continua ativo."
  fi
  kill -0 "$STATE30_PID" 2>/dev/null ||
      fail "O novo coordenador do Estado 30 não permaneceu ativo."

  # Confirmar a sobrevivência dos mesmos dez processos municipais.
  for pid in $MUNI30_PIDS; do
      kill -0 "$pid" 2>/dev/null ||
          fail "Processo municipal original PID $pid não sobreviveu à queda."
      nome_pid=$(ps -p "$pid" -o comm= 2>/dev/null | tr -d " ")
      [ "$nome_pid" = "estado" ] ||
          fail "PID $pid não corresponde mais a um processo municipal."
      estado_pid=$(ps -p "$pid" -o stat= 2>/dev/null | tr -d " ")
      case "$estado_pid" in
          Z*|z*) fail "Processo municipal original PID $pid está como zumbi." ;;
      esac
  done

  # As portas municipais originais devem continuar abertas.
  for municipio in $(seq 300 309); do
      porta=$((20000 + municipio))
      ss -ltn 2>/dev/null | grep -F "127.0.0.1:$porta " >/dev/null ||
          fail "Porta do Município $municipio não permaneceu ativa."
  done

  # O coordenador recuperado não deve criar filhos municipais novos.
  NOVOS_MUNICIPIOS="$(capture_children "$STATE30_PID")"
  [ -z "$NOVOS_MUNICIPIOS" ] ||
      fail "Estado 30 criou novos processos municipais: $NOVOS_MUNICIPIOS"

  echo "Estado 30 reutilizou os dez Municípios sobreviventes após perda do ACK."

cycle=$(read_u64 "$TMP/state30/data/municipios/municipio_300.bin" 96)
[ "$cycle" -gt 0 ] || fail "Identificador de ciclo não foi persistido."
for municipio in $(seq 300 309) $(seq 310 319); do
    if [ "$municipio" -lt 310 ]; then pasta=state30; else pasta=state31; fi
    arquivo="$TMP/$pasta/data/municipios/municipio_${municipio}.bin"
    [ "$(read_u64 "$arquivo" 96)" = "$cycle" ] || \
        fail "Município $municipio não aplicou o ciclo recuperado."
    [ "$(read_u32 "$arquivo" 104)" = 50 ] || \
        fail "Município $municipio não persistiu as 50 consultas do ciclo."
    [ "$(read_u32 "$arquivo" 108)" = 50 ] || \
        fail "Município $municipio não persistiu as 50 vacinas do ciclo."
done

# O log do processo filho é compartilhado com o coordenador. A cota do
# Município 304 precisa aparecer uma única vez, embora o RPC tenha sido
# repetido depois do crash, pois o segundo pedido é idempotente.
linhas=$(grep -Fc "[RPC Estado] Município 304 recebeu cota do ciclo $cycle:" \
    "$TMP/estado30.log" || true)
[ "$linhas" = 1 ] || fail "A cota do Município 304 foi aplicada mais de uma vez (registros=$linhas)."

echo "integration_repass_lost_municipal_ack: OK (Federação encerrou após ACK estadual; distribuição municipal permaneceu pendente; reinício retomou a aplicação sem duplicar cotas)"
