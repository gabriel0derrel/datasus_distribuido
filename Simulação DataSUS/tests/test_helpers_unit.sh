#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tests/test_helpers.sh"
TMP=$(mktemp "${TMPDIR:-/tmp}/simulacro-helper-test.XXXXXX")
trap 'rm -f "$TMP"' EXIT HUP INT TERM

printf 'process initialized\ntransaction confirmed\n' > "$TMP"
wait_for_text "$TMP" 'process initialized' 5 || {
    echo 'test_helpers_unit: FAIL (não encontrou texto existente)' >&2
    exit 1
}
if wait_for_text "$TMP" 'text that does not exist' 2; then
    echo 'test_helpers_unit: FAIL (aceitou texto ausente)' >&2
    exit 1
fi

LINHAS_ANTES=$(wc -l < "$TMP" | tr -d ' ')
printf 'reconnection completed\n' >> "$TMP"
wait_for_text_after_line "$TMP" 'reconnection completed' "$LINHAS_ANTES" 5 || {
    echo 'test_helpers_unit: FAIL (não encontrou texto novo após a linha de referência)' >&2
    exit 1
}
if wait_for_text_after_line "$TMP" 'process initialized' "$LINHAS_ANTES" 2; then
    echo 'test_helpers_unit: FAIL (aceitou texto antigo anterior à linha de referência)' >&2
    exit 1
fi

PORT=$(allocate_tcp_port)
case "$PORT" in
    ''|*[!0-9]*) echo 'test_helpers_unit: FAIL (porta não numérica)' >&2; exit 1 ;;
esac
[ "$PORT" -ge 1 ] && [ "$PORT" -le 65535 ] || {
    echo 'test_helpers_unit: FAIL (porta fora do intervalo TCP)' >&2
    exit 1
}
echo 'test_helpers_unit: OK (wait_for_text, wait_for_text_after_line positivo/negativo e alocação de porta)'
