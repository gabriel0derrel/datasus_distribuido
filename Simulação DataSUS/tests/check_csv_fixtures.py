#!/usr/bin/env python3
"""Valida as massas sintéticas CSV entregues com a demonstração padrão."""
from __future__ import annotations

import csv
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
USERS = ROOT / "usuarios"


def main() -> int:
    expected_files = {f"municipio_{i}.csv" for i in range(20)}
    present_files = {p.name for p in USERS.glob("municipio_*.csv")}
    if present_files != expected_files:
        missing = sorted(expected_files - present_files)
        extra = sorted(present_files - expected_files)
        raise SystemExit(f"conjunto de CSVs incorreto; ausentes={missing}; extras={extra}")

    total = 0
    for serving_id in range(20):
        state = serving_id // 10
        local = serving_id % 10
        path = USERS / f"municipio_{serving_id}.csv"
        with path.open(newline="", encoding="ascii") as handle:
            reader = csv.DictReader(handle)
            if reader.fieldnames != ["user_id", "service"]:
                raise SystemExit(f"cabeçalho inválido: {path}")
            rows = list(reader)
        if len(rows) != 3:
            raise SystemExit(f"esperadas 3 linhas em {path}, encontradas {len(rows)}")

        decoded = []
        for row in rows:
            value = int(row["user_id"])
            service = row["service"]
            if value < 0 or value >= (1 << 64) or service not in {"0", "1"}:
                raise SystemExit(f"registro inválido: {path}: {row}")
            decoded.append(((value >> 13) & 0x1F, value & 0x1FFF, service))

        if decoded[0] != (state, serving_id, "0"):
            raise SystemExit(f"linha do próprio Município inválida: {path}: {decoded[0]}")
        expected_intra = (state, state * 10 + ((local + 1) % 10), "1")
        expected_inter = (1 - state, (1 - state) * 10 + local, "0")
        if decoded[1] != expected_intra or decoded[2] != expected_inter:
            raise SystemExit(f"origens intra/interestadual inválidas: {path}: {decoded}")
        total += len(rows)

    print(f"check_csv_fixtures: OK ({len(expected_files)} arquivos, {total} solicitações sintéticas válidas)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
