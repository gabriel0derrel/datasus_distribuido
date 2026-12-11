#!/bin/sh
set -eu

if ! command -v rpcinfo >/dev/null 2>&1; then
    echo "ERRO: rpcinfo não encontrado. Instale rpcbind e rpcsvc-proto." >&2
    exit 1
fi
if ! rpcinfo -p 127.0.0.1 >/dev/null 2>&1; then
    echo "ERRO: rpcbind não está respondendo em 127.0.0.1. Inicie o serviço rpcbind." >&2
    exit 1
fi

echo "check_rpcbind: OK (rpcbind respondendo em 127.0.0.1)"
