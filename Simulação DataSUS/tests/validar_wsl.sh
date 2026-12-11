#!/usr/bin/env bash
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
# ZIP timestamps can appear in the future when an archive created in UTC is
# extracted by WSL using local time. A clean build follows, so normalize mtimes
# without changing file contents or SHA-256 manifest values.
find "$ROOT" -type f ! -path "$ROOT/build/*" -exec touch -- {} +
STAMP="$(date +%Y%m%d-%H%M%S)"
LOG_DIR="$ROOT/evidencias/validacao"
mkdir -p "$LOG_DIR"
LOG="$LOG_DIR/validacao-wsl-$STAMP.log"
exec > >(tee -a "$LOG") 2>&1

printf '=== VALIDACAO SIMULACRO DATASUS REVISAO 2.7.8 ===\n'
printf 'Data: %s\n' "$(date --iso-8601=seconds)"
printf 'Raiz: %s\n' "$ROOT"
printf 'Log: %s\n\n' "$LOG"

for bin in make cc python3 rpcinfo; do
  if ! command -v "$bin" >/dev/null 2>&1; then
    echo "ERRO: comando obrigatório não encontrado: $bin"
    echo "Instale: sudo apt install build-essential make libtirpc-dev rpcbind rpcsvc-proto python3"
    exit 2
  fi
done

if ! rpcinfo -p 127.0.0.1 >/dev/null 2>&1; then
  echo 'rpcbind não respondeu; tentando iniciar o serviço com sudo.'
  sudo service rpcbind start
fi
rpcinfo -p 127.0.0.1

JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '2')"
make clean
make -j"$JOBS" all test build/test_rpc_bad_crc build/test_rpc_idempotency \
  CFLAGS='-std=c11 -O2 -g -Wall -Wextra -Wpedantic -Werror -MMD -MP'
make integration

python3 - <<'PY'
from pathlib import Path
import hashlib
root = Path('.')
manifest = root / 'MANIFEST_SHA256.txt'
problems = []
for line in manifest.read_text().splitlines():
    if not line.strip():
        continue
    digest, rel = line.split('  ', 1)
    path = root / rel
    if not path.is_file():
        problems.append(f'ausente: {rel}')
        continue
    actual = hashlib.sha256(path.read_bytes()).hexdigest()
    if actual != digest:
        problems.append(f'hash divergente: {rel}')
if problems:
    raise SystemExit('\n'.join(problems))
print(f'MANIFEST_SHA256: OK ({sum(1 for x in manifest.read_text().splitlines() if x.strip())} arquivos)')
PY

printf '\nRESULTADO: SUCESSO\n'
printf 'Log de validação: %s\n' "$LOG"
