#!/usr/bin/env python3
"""Integração TCP Federação-Estado com Estados simulados e CRC32 real.

Este ensaio não substitui a integração ONC RPC Município-Estado. Ele testa o
contrato de relatório, validação das dívidas estaduais x municipais,
agrupamento por Município global, alocação e ACK final da Federação.
"""
from __future__ import annotations

import os
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
import zlib
from pathlib import Path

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


def frame(kind: int, body: bytes) -> bytes:
    checksum = zlib.crc32(body) & 0xFFFFFFFF
    payload = struct.pack(">I", checksum) + body
    return struct.pack(">IBBI", MAGIC, VERSION, kind, len(payload)) + payload


def recv_exact(sock: socket.socket, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise EOFError("conexão encerrada antes do quadro completo")
        data.extend(part)
    return bytes(data)


def recv_frame(sock: socket.socket) -> tuple[int, bytes]:
    header = recv_exact(sock, 10)
    magic, version, kind, payload_size = struct.unpack(">IBBI", header)
    if magic != MAGIC or version != VERSION or payload_size < 4 or payload_size > 4100:
        raise AssertionError("cabeçalho de quadro inválido")
    payload = recv_exact(sock, payload_size)
    expected = struct.unpack(">I", payload[:4])[0]
    body = payload[4:]
    if zlib.crc32(body) & 0xFFFFFFFF != expected:
        raise AssertionError("CRC32 do quadro inválido")
    return kind, body


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class FakeState(threading.Thread):
    def __init__(self, state_id: int, port: int, fed_port: int,
                 state_debts: dict[tuple[int, int], int],
                 municipal_debt: tuple[int, int, int, int] | None):
        super().__init__(daemon=True)
        self.state_id = state_id
        self.port = port
        self.fed_port = fed_port
        self.state_debts = state_debts
        self.municipal_debt = municipal_debt
        self.server = socket.socket()
        self.server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.server.bind(("127.0.0.1", port))
        self.server.listen(1)
        self.error: BaseException | None = None
        self.allocation: dict[str, object] | None = None
        self.registered = threading.Event()

    def register(self) -> None:
        with socket.create_connection(("127.0.0.1", self.fed_port), timeout=5) as s:
            address = b"127.0.0.1"
            body = bytes([self.state_id]) + struct.pack(">H", self.port) + bytes([len(address)]) + address
            s.sendall(frame(MSG_FED_REGISTER, body))
            kind, response = recv_frame(s)
            if kind != MSG_FED_REGISTER_ACK or response != b"\x01":
                raise AssertionError(f"cadastro rejeitado para Estado {self.state_id}")
        self.registered.set()

    def run(self) -> None:
        try:
            self.register()
            self.server.settimeout(15)
            conn, _ = self.server.accept()
            with conn:
                conn.settimeout(15)
                kind, hello = recv_frame(conn)
                if kind != MSG_FED_HELLO or hello != bytes([self.state_id]):
                    raise AssertionError("handshake de Federação inválido")
                conn.sendall(frame(MSG_FED_HELLO_ACK, b"\x01"))
                kind, request = recv_frame(conn)
                if kind != MSG_FED_TABLE_REQUEST or len(request) != 8:
                    raise AssertionError("solicitação mensal inválida")
                cycle = struct.unpack(">Q", request)[0]
                table = [0] * 64
                for (debtor_state, service), quantity in self.state_debts.items():
                    table[2 * debtor_state + service] = quantity
                records = []
                if self.municipal_debt is not None:
                    debtor_state, debtor_muni, consultations, vaccines = self.municipal_debt
                    records.append(struct.pack(">BBHII", debtor_state, 0, debtor_muni,
                                               consultations, vaccines))
                obligations = (0, 0)
                report = struct.pack(">Q", cycle)
                report += b"".join(struct.pack(">I", v) for v in table)
                report += struct.pack(">III", obligations[0], obligations[1], len(records))
                report += b"".join(records)
                conn.sendall(frame(MSG_STATE_DEBT_TABLE, report))

                kind, allocation = recv_frame(conn)
                if kind != MSG_FED_ALLOCATION or len(allocation) < 28:
                    raise AssertionError("mensagem de compensação inválida")
                alloc_cycle, consultations, vaccines, deficit_c, deficit_v, count = \
                    struct.unpack(">QIIIII", allocation[:28])
                if alloc_cycle != cycle or len(allocation) != 28 + 12 * count:
                    raise AssertionError("ciclo ou tamanho da compensação inválido")
                entries = []
                cursor = 28
                for _ in range(count):
                    muni, reserved, q, v = struct.unpack(">HHII", allocation[cursor:cursor + 12])
                    if reserved != 0:
                        raise AssertionError("campo reservado deveria ser zero")
                    entries.append((muni, q, v))
                    cursor += 12
                self.allocation = {
                    "stock": (consultations, vaccines),
                    "deficit": (deficit_c, deficit_v),
                    "municipal_debits": entries,
                }
                conn.sendall(frame(MSG_STATE_ALLOCATION_ACK,
                                   struct.pack(">QB", cycle, 1)))
        except BaseException as exc:  # propagate thread failures to test runner
            self.error = exc
        finally:
            self.server.close()


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    fed_port = free_port()
    state_ports = [free_port(), free_port()]
    with tempfile.TemporaryDirectory(prefix="datasus-fed-wire-") as temp:
        log_path = Path(temp) / "federacao.log"
        with log_path.open("w+") as log:
            proc = subprocess.Popen(
                [str(root / "build/federacao"), "--bind", "127.0.0.1",
                 "--port", str(fed_port), "--interval-seconds", "0",
                 "--data-dir", str(Path(temp) / "data")],
                cwd=root, stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT,
                text=True,
            )
            states = [
                # State 0 reports that State 1 owes 2 consultations and 3 vaccines
                # from global municipality 10.
                FakeState(0, state_ports[0], fed_port,
                          {(1, 0): 2, (1, 1): 3}, (1, 10, 2, 3)),
                # State 1 reports that State 0 owes 1 consultation and 1 vaccine
                # from global municipality 0.
                FakeState(1, state_ports[1], fed_port,
                          {(0, 0): 1, (0, 1): 1}, (0, 0, 1, 1)),
            ]
            try:
                deadline = time.time() + 8
                while time.time() < deadline:
                    try:
                        with socket.create_connection(("127.0.0.1", fed_port), timeout=0.2):
                            break
                    except OSError:
                        time.sleep(0.05)
                else:
                    raise AssertionError("Federação não abriu a porta TCP")
                for state in states:
                    state.start()
                registration_deadline = time.time() + 5
                while time.time() < registration_deadline and not all(
                    state.registered.is_set() for state in states
                ):
                    time.sleep(0.02)
                if not all(state.registered.is_set() for state in states):
                    raise AssertionError("Estados simulados não conseguiram se registrar")
                proc.stdin.write("settle\n")
                proc.stdin.flush()
                for state in states:
                    state.join(timeout=20)
                if any(state.is_alive() for state in states):
                    raise AssertionError("Estado simulado não concluiu o protocolo")
                for state in states:
                    if state.error:
                        raise state.error
                a0, a1 = states[0].allocation, states[1].allocation
                if a0 is None or a1 is None:
                    raise AssertionError("Federação não enviou todas as alocações")
                if a0["stock"] != (501, 502) or a1["stock"] != (499, 498):
                    raise AssertionError(f"estoques inesperados: {a0['stock']} / {a1['stock']}")
                if a0["municipal_debits"] != [(0, 1, 1)]:
                    raise AssertionError(f"débitos municipais agrupados de Estado 0: {a0}")
                if a1["municipal_debits"] != [(10, 2, 3)]:
                    raise AssertionError(f"débitos municipais agrupados de Estado 1: {a1}")
                if a0["deficit"] != (0, 0) or a1["deficit"] != (0, 0):
                    raise AssertionError("déficit inesperado")
                time.sleep(0.8)
                proc.stdin.write("quit\n")
                proc.stdin.flush()
                proc.wait(timeout=5)
                log.flush()
                contents = log_path.read_text(errors="replace")
                if "Ciclo " not in contents or "finalizado" not in contents:
                    raise AssertionError("diário da Federação não finalizou o ciclo")
                print("integration_federation_protocol: OK (2 Estados, CRC, pilhas municipais, agregação, estoques, ACK e finalização)")
                return 0
            finally:
                for state in states:
                    if state.is_alive():
                        try:
                            state.server.close()
                        except OSError:
                            pass
                if proc.poll() is None:
                    proc.send_signal(signal.SIGTERM)
                    try:
                        proc.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=3)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
