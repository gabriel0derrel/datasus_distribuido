#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
FED="$ROOT/build/federacao"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-repass-five.XXXXXX")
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
    echo "--- Federação ---" >&2; cat "$FED_LOG" 2>/dev/null || true
    echo "--- Estado 30 ---" >&2; cat "$TMP/estado30.log" 2>/dev/null || true
    echo "--- Estado 31 ---" >&2; cat "$TMP/estado31.log" 2>/dev/null || true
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
read_u64() { od -An -tu8 -j "$2" -N 8 "$1" | tr -d ' \n'; }
read_u32() { od -An -tu4 -j "$2" -N 4 "$1" | tr -d ' \n'; }

FED_PORT=$(allocate_tcp_port); STATE30_PORT=$(allocate_tcp_port); STATE31_PORT=$(allocate_tcp_port)
mkdir -p "$TMP/federacao/data" "$TMP/state30/csv" "$TMP/state31/csv"
mkfifo "$FIFO"; exec 3<>"$FIFO"
"$FED" --bind 127.0.0.1 --port "$FED_PORT" --interval-seconds 0 \
    --data-dir "$TMP/federacao/data" <"$FIFO" >"$FED_LOG" 2>&1 &
FED_PID=$!
DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_ACKS=5 "$STATE" --id 30 --port "$STATE30_PORT" \
    --bind 127.0.0.1 --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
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
wait_for_text "$TMP/estado30.log" "Ponto de pausa de teste atingido: DATASUS_TEST_PAUSE_AFTER_MUNICIPAL_ACKS=5." || \
    fail "Estado 30 não chegou à quinta confirmação municipal."

# A quinta confirmação já foi sincronizada no snapshot estadual. O coordenador
# cai antes de as cinco cotas restantes serem entregues.
STATE30_OLD_PID=$STATE30_PID
kill -KILL "$STATE30_OLD_PID" 2>/dev/null ||
    fail "Não foi possível enviar SIGKILL ao coordenador antigo do Estado 30."
if wait "$STATE30_OLD_PID" 2>/dev/null; then
    fail "O coordenador antigo do Estado 30 terminou normalmente, não por SIGKILL."
else
    STATE30_WAIT_STATUS=$?
fi
[ "$STATE30_WAIT_STATUS" -ne 0 ] ||
    fail "A espera pelo coordenador antigo não registrou a queda esperada."
STATE30_PID=
wait_for_text "$FED_LOG" "Repasse concluído para o Estado 31" 600 || \
    fail "Federação não processou o Estado 31 após a queda do Estado 30."

"$STATE" --id 30 --port "$STATE30_PORT" --bind 127.0.0.1 \
    --anunciar 127.0.0.1 --federacao "127.0.0.1:$FED_PORT" \
    --data-dir "$TMP/state30/data" --csv-dir "$TMP/state30/csv" \
    >>"$TMP/estado30.log" 2>&1 &
STATE30_PID=$!
wait_for_text "$TMP/estado30.log" "concluiu duravelmente o ciclo de repasse" 1200 || \
    fail "Estado 30 não completou os cinco ACKs restantes."
wait_for_text "$FED_LOG" "Repasse: 2 Estado(s) responderam; 2 confirmaram." 600 || \
    fail "Federação não finalizou o ciclo depois da recuperação parcial."
# A confirmação estadual não espera a distribuição municipal. Aguardar o
# Estado 31 completar sua própria distribuição antes de inspecionar 20 arquivos.
wait_for_text "$TMP/estado31.log" "concluiu duravelmente o ciclo de repasse" 1200 || \
    fail "Estado 31 não concluiu duravelmente a distribuição dos dez Municípios."

  # O coordenador antigo precisa estar encerrado e o novo continuar ativo.
  if kill -0 "$STATE30_OLD_PID" 2>/dev/null; then
      fail "O coordenador antigo do Estado 30 ainda está ativo."
  fi
  kill -0 "$STATE30_PID" 2>/dev/null ||
      fail "O novo coordenador do Estado 30 não permaneceu ativo."

  # Os dez processos municipais originais precisam continuar vivos.
  for pid in $MUNI30_PIDS; do
      kill -0 "$pid" 2>/dev/null ||
          fail "Processo municipal original PID $pid não sobreviveu à queda."
      estado_pid=$(ps -p "$pid" -o stat= 2>/dev/null | tr -d " ")
      case "$estado_pid" in
          Z*|z*) fail "Processo municipal original PID $pid está como zumbi." ;;
      esac
  done

  # As portas dos dez Municípios do Estado 30 precisam continuar abertas.
  for municipio in $(seq 300 309); do
      porta=$((20000 + municipio))
      ss -ltn 2>/dev/null | grep -F "127.0.0.1:$porta " >/dev/null ||
          fail "Porta do Município $municipio não permaneceu ativa."
  done

  # Não deve haver novos processos municipais filhos do coordenador.
  NOVOS_MUNICIPIOS="$(capture_children "$STATE30_PID")"
  [ -z "$NOVOS_MUNICIPIOS" ] ||
      fail "Estado 30 criou novos processos municipais: $NOVOS_MUNICIPIOS"

  echo "Estado 30 reutilizou os dez Municípios sobreviventes após cinco ACKs."

cycle=$(read_u64 "$TMP/state30/data/municipios/municipio_300.bin" 96)
[ "$cycle" -gt 0 ] || fail "Identificador de ciclo não foi persistido."
for municipio in $(seq 300 309) $(seq 310 319); do
    arquivo="$TMP/state$( [ "$municipio" -lt 310 ] && echo 30 || echo 31 )/data/municipios/municipio_${municipio}.bin"
    [ "$(read_u64 "$arquivo" 96)" = "$cycle" ] || \
        fail "Município $municipio não confirmou o mesmo ciclo."
    [ "$(read_u32 "$arquivo" 104)" = 50 ] || \
        fail "Município $municipio não persistiu as 50 consultas do ciclo."
    [ "$(read_u32 "$arquivo" 108)" = 50 ] || \
        fail "Município $municipio não persistiu as 50 vacinas do ciclo."
done

echo "integration_repass_after_five: OK (Estado caiu após cinco ACKs; cinco cotas restantes recuperadas; nenhum Município reaplicou o ciclo)"
