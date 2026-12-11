#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
STATE="$ROOT/build/estado"
TMP=$(mktemp -d "${TMPDIR:-/tmp}/simulacro-aed-debt-width.XXXXXX")
STATE_PID=

cleanup() {
    if [ -n "${STATE_PID:-}" ]; then
        kill -TERM "$STATE_PID" 2>/dev/null || true
        wait "$STATE_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT HUP INT TERM

fail() {
    echo "ERRO: $*" >&2
    cat "$TMP/estado31.log" 2>/dev/null || true
    exit 1
}

wait_for_count() {
    file=$1
    pattern=$2
    expected=$3
    attempts=${4:-1800}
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

mkdir -p "$TMP/csv"
# 256 atendimentos interestaduais: a implementação usa int32_t[64], portanto
# não pode truncar a dívida em 255 como acontecia no snapshot legado uint8_t.
next_person=1
municipio=310
while [ "$municipio" -le 315 ]; do
    arquivo="$TMP/csv/municipio_${municipio}.csv"
    printf 'user_id,service\n' > "$arquivo"
    if [ "$municipio" -le 314 ]; then quantidade=43; else quantidade=41; fi
    linha=0
    while [ "$linha" -lt "$quantidade" ]; do
        user_id=$(( (next_person << 18) | (30 << 13) | 300 ))
        printf '%s,0\n' "$user_id" >> "$arquivo"
        next_person=$((next_person + 1))
        linha=$((linha + 1))
    done
    municipio=$((municipio + 1))
done

STATE_PORT=$(allocate_tcp_port)
"$STATE" --id 31 --port "$STATE_PORT" --bind 127.0.0.1 --anunciar 127.0.0.1 \
    --federacao "127.0.0.1:$(allocate_tcp_port)" \
    --data-dir "$TMP/data" --csv-dir "$TMP/csv" \
    >"$TMP/estado31.log" 2>&1 &
STATE_PID=$!

wait_for_text "$TMP/estado31.log" "Estado 31 ouvindo" || fail "Estado 31 não iniciou."
wait_for_count "$TMP/estado31.log" 'consulta registrada para o usuário' 256 || \
    fail "Não foram registradas as 256 consultas CSV."
wait_for_count "$TMP/estado31.log" 'operação [0-9]+ confirmada;' 256 || \
    fail "Nem todas as 256 operações receberam confirmação definitiva."

STATE_FILE="$TMP/data/estado_31/estado_persistente.bin"
[ -f "$STATE_FILE" ] || fail "Snapshot do Estado não foi criado."
# Layout v4: cabeçalho de 8 bytes seguido por int32_t dividas[64].
[ "$(read_u32_at_offset "$STATE_FILE" $((8 + 60 * 4)))" = 256 ] || \
    fail "A dívida estadual não preservou o valor 256 em int32_t."

consumidos=0
municipio=310
while [ "$municipio" -le 315 ]; do
    arquivo="$TMP/data/municipios/municipio_${municipio}.bin"
    [ -f "$arquivo" ] || fail "Snapshot municipal $municipio ausente."
    saldo=$(read_u32_at_offset "$arquivo" 8)
    pendentes=$(read_u32_at_offset "$arquivo" 40)
    [ "$pendentes" = 0 ] || fail "Município $municipio ainda possui operações pendentes."
    consumidos=$((consumidos + 50 - saldo))
    municipio=$((municipio + 1))
done
[ "$consumidos" = 256 ] || fail "Foram consumidas $consumidos unidades; esperavam-se 256."

registros=$(grep -Ec 'consulta registrada para o usuário' "$TMP/estado31.log" || true)
confirmacoes=$(grep -Ec 'operação [0-9]+ confirmada;' "$TMP/estado31.log" || true)
[ "$registros" = 256 ] || fail "Foram registrados $registros atendimentos; esperavam-se 256."
[ "$confirmacoes" = 256 ] || fail "Foram confirmados $confirmacoes atendimentos; esperavam-se 256."

echo "integration_debt_limit: OK (256 dívidas interestaduais persistidas em int32_t; nenhum truncamento em 255; 256 confirmações; nenhuma pendência)"
