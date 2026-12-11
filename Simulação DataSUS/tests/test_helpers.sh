#!/bin/sh

# Escolhe uma porta TCP disponível no endereço de loopback usando o alocador
# efêmero do kernel. O socket é fechado imediatamente antes de iniciar o
# processo testado; os testes da suíte são executados sequencialmente.
allocate_tcp_port() {
    python3 - <<'PY'
import socket

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
    sock.bind(("127.0.0.1", 0))
    print(sock.getsockname()[1])
PY
}


# Aguarda até que um arquivo de log contenha um texto literal.
# O arquivo pode ainda não existir enquanto o processo testado inicializa.
wait_for_text() {
    file=$1
    expected=$2
    attempts=${3:-300}
    count=0

    while [ "$count" -lt "$attempts" ]; do
        if [ -f "$file" ] && grep -Fq "$expected" "$file" 2>/dev/null; then
            return 0
        fi
        count=$((count + 1))
        sleep 0.1
    done
    return 1
}


# Aguarda uma mensagem escrita depois de uma linha de referência.
# É usado quando o mesmo arquivo registra mais de uma geração de processo,
# evitando que uma mensagem antiga satisfaça a espera de uma reconexão nova.
wait_for_text_after_line() {
    file=$1
    expected=$2
    first_line=$3
    attempts=${4:-300}
    count=0

    case "$first_line" in
        ''|*[!0-9]*) return 1 ;;
    esac

    while [ "$count" -lt "$attempts" ]; do
        if [ -f "$file" ] &&
           tail -n "+$((first_line + 1))" "$file" 2>/dev/null |
               grep -Fq "$expected"; then
            return 0
        fi
        count=$((count + 1))
        sleep 0.1
    done
    return 1
}
