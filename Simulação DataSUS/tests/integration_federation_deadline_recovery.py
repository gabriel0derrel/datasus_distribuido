#!/usr/bin/env python3
"""Regressão TCP: prazo vencido, novo registro, retomada e finalização.

Usa Estados simulados apenas para exercitar o protocolo TCP Federação-Estado.
A integração ONC RPC Município-Estado e os prazos reais de 240/300 s são
validados separadamente pelos demais ensaios WSL.
"""
from __future__ import annotations

import pathlib
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
import zlib

MAGIC = 0x44535553
VERSION = 1
MSG_FED_REGISTER = 1
MSG_FED_REGISTER_ACK = 2
MSG_FED_HELLO = 3
MSG_FED_HELLO_ACK = 4
MSG_FED_TABLE_REQUEST = 5
MSG_STATE_DEBT_TABLE = 6
MSG_FED_ALLOCATION = 7
MSG_STATE_ALLOCATION_ACK = 8

ROOT = pathlib.Path(__file__).resolve().parents[1]
FEDERATION = ROOT / "build" / "federacao"
SEED = ROOT / "build" / "seed_expired_federation"


def make_frame(kind: int, body: bytes = b"") -> bytes:
    checksum = zlib.crc32(body) & 0xFFFFFFFF
    payload = struct.pack(">I", checksum) + body
    return struct.pack(">IBBI", MAGIC, VERSION, kind, len(payload)) + payload


def receive_exact(sock: socket.socket, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError("conexão encerrada durante quadro TCP")
        data.extend(part)
    return bytes(data)


def receive_frame(sock: socket.socket) -> tuple[int, bytes]:
    header = receive_exact(sock, 10)
    magic, version, kind, size = struct.unpack(">IBBI", header)
    if magic != MAGIC or version != VERSION or not 4 <= size <= 4100:
        raise AssertionError("cabeçalho TCP inválido")
    payload = receive_exact(sock, size)
    body = payload[4:]
    checksum = struct.unpack(">I", payload[:4])[0]
    if checksum != (zlib.crc32(body) & 0xFFFFFFFF):
        raise AssertionError("CRC32 inválido no quadro TCP")
    return kind, body


def unused_tcp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
        probe.bind(("127.0.0.1", 0))
        return int(probe.getsockname()[1])


class SimulatedState(threading.Thread):
    def __init__(self, state_id: int, federation_port: int, delay: float = 0.0):
        super().__init__(daemon=True)
        self.state_id = state_id
        self.federation_port = federation_port
        self.delay = delay
        self.state_port = unused_tcp_port()
        self.server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.server.bind(("127.0.0.1", self.state_port))
        self.server.listen(1)
        self.server.settimeout(12)
        self.error: BaseException | None = None

    def run(self) -> None:
        try:
            if self.delay:
                time.sleep(self.delay)
            with socket.create_connection(
                ("127.0.0.1", self.federation_port), timeout=5
            ) as registration:
                address = b"127.0.0.1"
                body = (
                    bytes([self.state_id])
                    + struct.pack(">H", self.state_port)
                    + bytes([len(address)])
                    + address
                )
                registration.sendall(make_frame(MSG_FED_REGISTER, body))
                kind, response = receive_frame(registration)
                if (kind, response) != (MSG_FED_REGISTER_ACK, b"\x01"):
                    raise AssertionError("Federação rejeitou o novo registro")

            connection, _ = self.server.accept()
            connection.settimeout(10)
            with connection:
                kind, body = receive_frame(connection)
                if (kind, body) != (MSG_FED_HELLO, bytes([self.state_id])):
                    raise AssertionError("handshake Federação-Estado inválido")
                connection.sendall(make_frame(MSG_FED_HELLO_ACK, b"\x01"))

                if self.state_id == 1:
                    kind, request = receive_frame(connection)
                    if kind != MSG_FED_TABLE_REQUEST or len(request) != 8:
                        raise AssertionError("pedido de corte de dívidas inválido")
                    cycle = struct.unpack(">Q", request)[0]
                    report = (
                        struct.pack(">Q", cycle)
                        + bytes(64 * 4)
                        + struct.pack(">III", 0, 0, 0)
                    )
                    connection.sendall(make_frame(MSG_STATE_DEBT_TABLE, report))

                kind, allocation = receive_frame(connection)
                if kind != MSG_FED_ALLOCATION or len(allocation) < 28:
                    raise AssertionError("alocação não recebida pelo Estado")
                cycle = struct.unpack(">Q", allocation[:8])[0]
                connection.sendall(
                    make_frame(MSG_STATE_ALLOCATION_ACK, struct.pack(">QB", cycle, 1))
                )
        except BaseException as exc:  # propagado ao processo principal do teste
            self.error = exc
        finally:
            self.server.close()


def wait_for_listener(port: int) -> None:
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.05)
    raise AssertionError("Federação não abriu sua porta TCP")


def main() -> int:
    if not FEDERATION.is_file() or not SEED.is_file():
        raise AssertionError("binários ausentes; execute make all e compile o fixture")

    with tempfile.TemporaryDirectory(prefix="datasus-deadline-recovery-") as temp:
        data_dir = pathlib.Path(temp) / "data"
        log_path = pathlib.Path(temp) / "federation.log"
        federation_port = unused_tcp_port()
        subprocess.run([str(SEED), str(data_dir)], check=True, timeout=5)

        with log_path.open("w+", encoding="utf-8") as log:
            federation = subprocess.Popen(
                [
                    str(FEDERATION),
                    "--bind", "127.0.0.1",
                    "--port", str(federation_port),
                    "--interval-seconds", "0",
                    "--data-dir", str(data_dir),
                ],
                stdin=subprocess.PIPE,
                stdout=log,
                stderr=subprocess.STDOUT,
                text=True,
            )
            states = [
                SimulatedState(0, federation_port),
                SimulatedState(1, federation_port, delay=0.5),
            ]
            try:
                wait_for_listener(federation_port)
                for state in states:
                    state.start()
                for state in states:
                    state.join(timeout=15)
                if any(state.is_alive() for state in states):
                    raise AssertionError("Estado simulado excedeu o prazo do teste")
                for state in states:
                    if state.error is not None:
                        raise AssertionError(
                            f"Estado simulado {state.state_id}: {state.error}"
                        )
                if federation.stdin is None:
                    raise AssertionError("entrada padrão da Federação indisponível")
                federation.stdin.write("quit\n")
                federation.stdin.flush()
                federation.wait(timeout=5)
            finally:
                for state in states:
                    if state.is_alive():
                        state.server.close()
                if federation.poll() is None:
                    federation.send_signal(signal.SIGTERM)
                    try:
                        federation.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        federation.kill()
                        federation.wait(timeout=3)

            log.flush()
            contents = log_path.read_text(encoding="utf-8", errors="replace")
            required = (
                "Prazo de retorno consumido",
                "Estado 1 retornou; retomando a etapa persistida do ciclo",
                "finalizado.",
            )
            missing = [item for item in required if item not in contents]
            if missing:
                raise AssertionError(
                    "Federação não concluiu recuperação; ausentes: "
                    + ", ".join(missing)
                    + "\nLog:\n"
                    + contents[-5000:]
                )

    print(
        "integration_federation_deadline_recovery: OK "
        "(prazo consumido, novo registro atendido, Estado retomado e ciclo finalizado)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
