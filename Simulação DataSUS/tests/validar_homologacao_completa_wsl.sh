#!/usr/bin/env bash
set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

mkdir -p evidencias/validacao
STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
LOG="evidencias/validacao/homologacao-completa-wsl-${STAMP}.log"

set +e
(
    set -euo pipefail

    echo "========== HOMOLOGACAO COMPLETA — SIMULACRO DATASUS =========="
    echo "Data: $(date -Is)"
    echo "Raiz: $ROOT"

    echo "========== 1. VALIDACAO RAPIDA COMPLETA =========="
    bash tests/validar_wsl.sh

    echo "========== 2. PRAZO REAL DE INDISPONIBILIDADE 240s =========="
    echo "Este ensaio deve ser executado nesta revisão; evidências de versões anteriores não substituem o teste."
    make integration-temporal

    echo "========== 3. TEMPORIZADOR AUTOMATICO REAL 300s =========="
    make integration-timer-300s

    echo "========== 4. ANALISE ESTATICA CLANG =========="
    for source in \
        common/domain.c \
        common/network.c \
        common/persistence.c \
        common/protocol.c \
        common/rpc_service.c \
        federacao/*.c \
        estado/*.c \
        municipio/*.c; do
        echo "CLANG: $source"
        clang --analyze \
            -std=c11 \
            -D_POSIX_C_SOURCE=200809L \
            $(pkg-config --cflags libtirpc) \
            -Iinclude -Iinclude/common -Iinclude/municipio \
            -Wall -Wextra -Wpedantic \
            -Xanalyzer -analyzer-output=text \
            "$source"
    done

    echo "========== 5. ANALISE ESTATICA GCC -fanalyzer =========="
    for source in \
        common/domain.c \
        common/network.c \
        common/persistence.c \
        common/protocol.c \
        common/rpc_service.c \
        federacao/*.c \
        estado/*.c \
        municipio/*.c; do
        echo "GCC: $source"
        gcc \
            -std=c11 -O0 -g \
            -Wall -Wextra -Wpedantic \
            -fanalyzer \
            -D_POSIX_C_SOURCE=200809L \
            $(pkg-config --cflags libtirpc) \
            -Iinclude -Iinclude/common -Iinclude/municipio \
            -c "$source" \
            -o "/tmp/aed-homologacao-$(basename "$source").o"
    done

    echo "========== 6. VERIFICACAO DE PROCESSOS RESIDUAIS =========="
    residuos=0
    while read -r pid comm; do
        case "$comm" in
            estado|federacao)
                executavel=$(readlink -f "/proc/$pid/exe" 2>/dev/null || true)
                case "$executavel" in
                    "$ROOT"/build/estado|"$ROOT"/build/federacao)
                        printf 'RESIDUAL: PID=%s EXEC=%s\n' "$pid" "$executavel"
                        residuos=1
                        ;;
                esac
                ;;
        esac
    done < <(ps -eo pid=,comm=)
    if [ "$residuos" -ne 0 ]; then
        echo "ERRO: processos Estado/Federação ainda estão ativos na árvore deste projeto."
        exit 1
    fi
    echo "OK: nenhum processo Estado/Federação residual na árvore deste projeto."

    echo "========== HOMOLOGACAO COMPLETA CONCLUIDA =========="
    echo "RESULTADO FINAL: APROVADO"
    echo "Data: $(date -Is)"
) 2>&1 | tee "$LOG"

RC=${PIPESTATUS[0]}
set -e

echo
echo "Log consolidado: $ROOT/$LOG"
if [ "$RC" -eq 0 ]; then
    echo "RESULTADO FINAL DA HOMOLOGACAO: APROVADO"
else
    echo "RESULTADO FINAL DA HOMOLOGACAO: REPROVADO — código $RC"
    exit "$RC"
fi
