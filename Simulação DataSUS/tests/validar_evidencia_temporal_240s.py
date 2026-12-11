#!/usr/bin/env python3
"""Valida evidências já capturadas do ensaio WSL de indisponibilidade de 240 s.

Não inicia processos, não altera arquivos e não substitui o ensaio temporal real.
"""
from __future__ import annotations

import hashlib
import re
import sys
from datetime import datetime
from pathlib import Path


def fail(message: str) -> None:
    print(f"EVIDENCIA_240S: FALHOU — {message}", file=sys.stderr)
    raise SystemExit(1)


def read(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        fail(f"não foi possível ler {path.name}: {exc}")


def exact_count(text: str, pattern: str, expected: int, label: str) -> None:
    found = len(re.findall(pattern, text, flags=re.MULTILINE))
    if found != expected:
        fail(f"{label}: esperado {expected}, encontrado {found}")


def main() -> None:
    if len(sys.argv) != 2:
        fail("uso: python3 tests/validar_evidencia_temporal_240s.py DIRETORIO_EVIDENCIAS")

    directory = Path(sys.argv[1]).expanduser().resolve()
    if not directory.is_dir():
        fail(f"diretório inexistente: {directory}")

    required = (
        "federacao.log", "estado0.log", "estado1.log", "rpcinfo.txt",
        "ciclo-iniciado.txt", "estado-inativo.txt",
        "tempo-espera-segundos.txt", "SHA256SUMS.txt",
    )
    missing = [name for name in required if not (directory / name).is_file()]
    if missing:
        fail("arquivos ausentes: " + ", ".join(missing))

    fed = read(directory / "federacao.log")
    state0 = read(directory / "estado0.log")
    state1 = read(directory / "estado1.log")

    cycle_match = re.search(
        r"Federação iniciou o ciclo persistente de repasse (\d+) para", fed
    )
    if not cycle_match:
        fail("não encontrou o identificador do ciclo no log da Federação")
    cycle = cycle_match.group(1)

    # A transição de inatividade e o retorno precisam pertencer ao mesmo ciclo.
    exact_count(
        fed,
        r"Estado 1 marcado inativo neste ciclo após o prazo de 4 minutos",
        1,
        "transição para Estado inativo",
    )
    exact_count(
        fed,
        rf"Estado 1 retornou; retomando a etapa persistida do ciclo {cycle}",
        1,
        "retorno e retomada do Estado 1",
    )
    for state_id in (0, 1):
        exact_count(
            fed,
            rf"Federação persistiu o corte de dívidas do Estado {state_id} no ciclo {cycle}",
            1,
            f"persistência do corte do Estado {state_id}",
        )

    # Estado 0 permanece vivo: seu log deve registrar cada confirmação municipal.
    state0_ids = re.findall(
        rf"Estado 0 confirmou Município (\d+) no ciclo {cycle} \(\d+/10\)",
        state0,
    )
    if sorted(state0_ids, key=int) != [str(i) for i in range(10)]:
        fail("Estado 0 não registrou exatamente uma confirmação para os Municípios 0–9")

    # Após a recuperação, os Municípios podem sobreviver ao coordenador.
    # Seus processos confirmam a persistência da cota via RPC. O coordenador
    # confirma o conjunto completo com o contador cumulativo 10/10; não se exige
    # que dez mensagens de progresso pós-reinício apareçam num mesmo processo.
    received: dict[int, int] = {i: 0 for i in range(10, 20)}
    receipt_pattern = re.compile(
        rf"\[RPC Estado\] Município (\d+) recebeu cota do ciclo {cycle}:",
        re.MULTILINE,
    )
    for match in receipt_pattern.finditer(state1):
        municipality = int(match.group(1))
        if municipality in received:
            received[municipality] += 1
    bad = {municipality: count for municipality, count in received.items() if count != 1}
    if bad:
        fail(f"recebimentos RPC dos Municípios 10–19 ausentes ou duplicados: {bad}")

    exact_count(
        state1,
        rf"Estado 1 confirmou Município \d+ no ciclo {cycle} \(10/10\)",
        1,
        "máscara cumulativa de dez confirmações do Estado 1",
    )
    exact_count(
        state1,
        rf"Estado concluiu duravelmente o ciclo de repasse {cycle}",
        1,
        "persistência durável do ciclo no Estado 1",
    )
    exact_count(
        state0,
        rf"Estado concluiu duravelmente o ciclo de repasse {cycle}",
        1,
        "persistência durável do ciclo no Estado 0",
    )
    exact_count(
        fed,
        rf"Repasse: 2 Estado\(s\) responderam; 2 confirmaram\. Ciclo {cycle} finalizado\.",
        1,
        "finalização do ciclo na Federação",
    )

    try:
        elapsed = int(read(directory / "tempo-espera-segundos.txt").strip())
    except ValueError:
        fail("tempo-espera-segundos.txt não contém um inteiro")
    if elapsed < 240:
        fail(f"tempo observado inferior a 240 segundos: {elapsed}")

    try:
        started = datetime.fromisoformat(read(directory / "ciclo-iniciado.txt").strip())
        inactive = datetime.fromisoformat(read(directory / "estado-inativo.txt").strip())
    except ValueError:
        fail("timestamps ISO 8601 inválidos nas evidências")
    observed = (inactive - started).total_seconds()
    if observed < 240:
        fail(f"timestamps mostram somente {observed:.1f} segundos")

    # Confere hashes de todos os arquivos listados no manifesto.
    manifest = read(directory / "SHA256SUMS.txt")
    checked = 0
    for line in manifest.splitlines():
        match = re.fullmatch(r"([0-9a-fA-F]{64})  (.+)", line)
        if not match:
            fail(f"linha inválida no SHA256SUMS.txt: {line!r}")
        expected, relative = match.groups()
        candidate = (directory / relative).resolve()
        if directory not in candidate.parents:
            fail(f"caminho fora do diretório de evidências no manifesto: {relative}")
        try:
            actual = hashlib.sha256(candidate.read_bytes()).hexdigest()
        except OSError as exc:
            fail(f"não foi possível conferir {relative}: {exc}")
        if actual.lower() != expected.lower():
            fail(f"hash divergente: {relative}")
        checked += 1

    if not (directory / "rpcinfo.txt").stat().st_size:
        fail("rpcinfo.txt está vazio")

    print(f"EVIDENCIA_240S: APROVADA — ciclo {cycle}")
    print(f"Prazo observado: {elapsed}s no arquivo; {observed:.1f}s entre timestamps")
    print("Estado 0: 10/10 Municípios; Estado 1: 10 cotas RPC e confirmação cumulativa 10/10")
    print("Federação: ambos os cortes persistidos, Estado 1 retomado e ciclo finalizado")
    print(f"Integridade: {checked} hashes conferidos")
    print("Observação: valida evidência de uma execução real anterior; não executa novamente o ensaio.")


if __name__ == "__main__":
    main()
