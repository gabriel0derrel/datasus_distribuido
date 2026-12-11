#!/usr/bin/env python3
"""Static guard against stale integration-test expectations.

This check does not replace runtime integration tests. It catches regressions
where tests continue to assert log messages or binary offsets from old layouts.
"""
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parents[1]
municipio = (root / "municipio/municipio.c").read_text(encoding="utf-8")
estado = (root / "estado/estado.c").read_text(encoding="utf-8")
makefile = (root / "Makefile").read_text(encoding="utf-8")
problems: list[str] = []

# The real process output must remain the source of truth for test assertions.
for token in (
    "%s registrada para o usuário",
    "operação %",
    'concluida ? "confirmada" : "rejeitada"',
):
    if token not in municipio:
        problems.append(f"municipio/municipio.c não contém o contrato de log esperado: {token}")

# State snapshots store 64 signed 32-bit entries after the 8-byte header.
if not re.search(r"struct estado_persistido\s*\{\s*uint32_t marca;\s*uint32_t versao;\s*int32_t dividas\[DEBT_TABLE_SIZE\];", estado, re.S):
    problems.append("Layout persistido do Estado não confirma int32_t dividas[64] após cabeçalho de 8 bytes.")

expected_integrations = {
    "integration_own_municipality.sh",
    "integration_local.sh",
    "integration_unregistered_origin.sh",
    "integration_state_recovery.sh",
    "integration_debt_limit.sh",
    "integration_debt_recovery.sh",
    "integration_repass_before_first_allocation.sh",
    "integration_repass_after_five.sh",
    "integration_repass_lost_municipal_ack.sh",
    "integration_federation_final_ack_recovery.sh",
    "integration_csv_live_append.sh",
    "integration_state_240s_recovery.sh",
    "integration_timer_300s.sh",
}
integration_files = sorted((root / "tests").glob("integration_*.sh"))
found_integrations = {path.name for path in integration_files}
missing = expected_integrations - found_integrations
unexpected = found_integrations - expected_integrations
if missing:
    problems.append(f"testes de integração ausentes: {', '.join(sorted(missing))}")
if unexpected:
    problems.append(f"testes de integração não auditados: {', '.join(sorted(unexpected))}")
for name in expected_integrations:
    if f"sh tests/{name}" not in makefile:
        problems.append(f"Makefile não executa {name} no alvo integration")

for path in integration_files:
    text = path.read_text(encoding="utf-8")
    for stale in (
        "consulta realizada",
        "vacina realizada",
        "sincronizada; restam",
    ):
        if stale in text:
            problems.append(f"{path.relative_to(root)} ainda espera mensagem obsoleta: {stale}")

for path in integration_files:
    text = path.read_text(encoding="utf-8")
    if "read_byte_at_offset" in text:
        problems.append(f"{path.name} ainda contém leitura de snapshot em byte isolado; revisar layout int32_t.")

# Current municipal snapshot v8 layout (native WSL ABI):
# available[0]=8, available[1]=16, pending_count=40, cycle=96,
# last allocation quotas=104/108, pending consultation obligation=112.
municipal_offsets = {
    "integration_local.sh": (
        '"$MUNI300" 16)', '"$MUNI301" 16)', '"$MUNI310" 16)',
    ),
    "integration_unregistered_origin.sh": ('"$MUNI_FILE" 16)',),
    "integration_csv_live_append.sh": (
        '"$MUNI1" 16)', '"$MUNI2" 16)', '"$MUNI10" 16)',
    ),
    "integration_state_recovery.sh": ('"$MUNI_FILE" 40)',),
    "integration_debt_limit.sh": ('"$arquivo" 40)',),
    "integration_debt_recovery.sh": (
        '"$MUNI300" 112)', '"$arquivo" 40)',
    ),
    "integration_repass_before_first_allocation.sh": (
        'municipio_300.bin" 96)', '"$arquivo" 96)',
        '"$arquivo" 104)', '"$arquivo" 108)',
    ),
    "integration_repass_after_five.sh": (
        'municipio_300.bin" 96)', '"$arquivo" 96)',
        '"$arquivo" 104)', '"$arquivo" 108)',
    ),
    "integration_repass_lost_municipal_ack.sh": (
        'municipio_300.bin" 96)', '"$arquivo" 96)',
        '"$arquivo" 104)', '"$arquivo" 108)',
    ),
}
for name, fragments in municipal_offsets.items():
    text = (root / "tests" / name).read_text(encoding="utf-8")
    for fragment in fragments:
        if fragment not in text:
            problems.append(f"{name} não consulta o campo do snapshot municipal v8 no offset correto: {fragment}")

for name in ("integration_debt_limit.sh", "integration_debt_recovery.sh"):
    text = (root / "tests" / name).read_text(encoding="utf-8")
    if "8 + 60 * 4" not in text:
        problems.append(f"{name} não verifica o índice 60 do vetor int32_t no offset correto.")
    if "Estado rejeitou a operação" in text or "uint8_t dividas" in text:
        problems.append(f"{name} ainda contém lógica legada baseada em limite uint8_t/255.")

# Essential scenario assertions: this makes accidental partial fixes fail
# before any RPC process starts, rather than one stale test at a time in WSL.
required_fragments = {
    "integration_own_municipality.sh": (
        "confirmada; saldo disponível: 49",
        "reserva pendente",
        "ID transacional",
        "test_rpc_idempotency",
        "test_rpc_bad_crc",
    ),
    "integration_local.sh": (
        "operação $OP_INTERNAL confirmada",
        "operação $OP_INTERSTATE confirmada",
        "500 consultas e 499 vacinas",
        "500 consultas e 501 vacinas",
        "Estado concluiu duravelmente o ciclo de repasse",
        "read_u64_at_offset",
    ),
    "integration_state_recovery.sh": (
        '"$MUNI_FILE" 8)" = 50',
        '"$MUNI_FILE" 40)" = 1',
        "operação $OPERATION_ID confirmada",
        '"$MUNI_FILE" 8)" = 49',
        'MUNI_PIDS_ORIGINAIS=$MUNI_PIDS',
        'wait_for_text_after_line "$STATE_LOG" "Estado 30 ouvindo"',
        'NOVOS_MUNICIPIOS=$(ps --ppid "$STATE_PID"',
        'for pid in $MUNI_PIDS_ORIGINAIS',
    ),
    "integration_unregistered_origin.sh": (
        "8 + 61 * 4",
        "operação $OPERATION_ID confirmada",
        "Repasse adiado: Estado 31 tem dívida com Estado 30",
    ),
    "integration_csv_live_append.sh": (
        "OP_INTRASTADUAL=",
        "OP_INTERESTADUAL=",
        "operação $OP_INTRASTADUAL confirmada",
        "operação $OP_INTERESTADUAL confirmada",
    ),
    "integration_debt_limit.sh": (
        "256 atendimentos interestaduais",
        "int32_t[64]",
        "256 operações receberam confirmação definitiva",
        "8 + 60 * 4",
    ),
    "integration_debt_recovery.sh": (
        "256 consultas realizadas",
        "244 consultas e 500 vacinas",
        "756 consultas e 500 vacinas",
        "206 consultas de obrigação pendente",
        "8 + 60 * 4",
    ),
    "integration_state_240s_recovery.sh": (
        "INICIO_EPOCH=$(date +%s)",
        "prazo de 4 minutos",
        '"$ELAPSED" -ge 240',
        "Estado 1 retornou; retomando a etapa persistida do ciclo",
        "STATE1_LOG_LINES_BEFORE_RESTART",
        'wait_for_text_after_line "$STATE1_LOG"',
        '>>"$STATE1_LOG"',
        'wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse"',
        'wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse"',
        "confirmação dos 20 Municípios",
    ),
    "integration_timer_300s.sh": (
        "--interval-seconds 300",
        "sleep 360",
        "Federação iniciou o ciclo persistente de repasse",
        "Repasse: 2 Estado(s) responderam; 2 confirmaram.",
        'wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse"',
        'wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse"',
        "confirmações municipais",
    ),
}
for name, fragments in required_fragments.items():
    text = (root / "tests" / name).read_text(encoding="utf-8")
    for fragment in fragments:
        if fragment not in text:
            problems.append(f"{name} perdeu a asserção de cenário obrigatória: {fragment}")

# The 240-second recovery case must not confuse Federation finalization with
# completion of the two independent municipal RPC distributions.
temporal = (root / "tests/integration_state_240s_recovery.sh").read_text(encoding="utf-8")
temporal_finalized = temporal.find('wait_for_text "$FED_LOG" "finalizado."')
temporal_state0_barrier = temporal.find('wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse"')
temporal_state1_barrier = temporal.find('wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse"')
temporal_state0_count = temporal.find("Estado 0 confirmou Município")
temporal_state1_count = temporal.find("Estado 1 confirmou Município")
if not (0 <= temporal_finalized < temporal_state0_barrier < temporal_state0_count and
        temporal_finalized < temporal_state1_barrier < temporal_state1_count):
    problems.append("integration_state_240s_recovery.sh deve aguardar conclusão durável dos dois Estados antes de contar confirmações municipais.")

timer = (root / "tests/integration_timer_300s.sh").read_text(encoding="utf-8")
timer_state0_barrier = timer.find('wait_for_text "$STATE0_LOG" "Estado concluiu duravelmente o ciclo de repasse"')
timer_state1_barrier = timer.find('wait_for_text "$STATE1_LOG" "Estado concluiu duravelmente o ciclo de repasse"')
timer_state0_count = timer.find("Estado 0 confirmou Município")
timer_state1_count = timer.find("Estado 1 confirmou Município")
if not (0 <= timer_state0_barrier < timer_state0_count and
        0 <= timer_state1_barrier < timer_state1_count):
    problems.append("integration_timer_300s.sh deve aguardar conclusão durável dos dois Estados antes de contar confirmações municipais.")

local_integration = (root / "tests/integration_local.sh").read_text(encoding="utf-8")
local_barrier = local_integration.find('"Estado concluiu duravelmente o ciclo de repasse"')
local_snapshot_read = local_integration.find('MUNI300="$TMP/estado30/data/municipios/municipio_300.bin"')
if local_barrier < 0 or local_snapshot_read < 0 or local_barrier > local_snapshot_read:
    problems.append("integration_local.sh deve aguardar a conclusão municipal durável dos dois Estados antes de ler snapshots.")

# The three crash-recovery scenarios inspect snapshots from both States. Their
# municipal distributions are independent of the ACK sent by each State to
# the Federation, so both durable-completion barriers must precede inspection.
for name in (
    "integration_repass_before_first_allocation.sh",
    "integration_repass_after_five.sh",
    "integration_repass_lost_municipal_ack.sh",
):
    text = (root / "tests" / name).read_text(encoding="utf-8")
    barrier = text.find('wait_for_text "$TMP/estado31.log" "concluiu duravelmente o ciclo de repasse"')
    snapshot = text.find('cycle=$(read_u64')
    if barrier < 0 or snapshot < 0 or barrier > snapshot:
        problems.append(f"{name} deve aguardar a conclusão municipal durável do Estado 31 antes de ler os snapshots.")

before_first = (root / "tests/integration_repass_before_first_allocation.sh").read_text(encoding="utf-8")
if '"$MUNI31_COUNT" -eq 10' not in before_first:
    problems.append("integration_repass_before_first_allocation.sh deve confirmar dez processos municipais também no Estado 31.")
if '"$arquivo" 104)' not in before_first or '"$arquivo" 108)' not in before_first:
    problems.append("integration_repass_before_first_allocation.sh deve conferir as duas cotas completas dos Municípios do Estado 31.")

# The recovery test's shared log descriptor must be O_APPEND from the first
# coordinator generation, because municipal children outlive that coordinator.
recovery_script = (root / "tests/integration_state_recovery.sh").read_text(encoding="utf-8")
if ': > "$STATE_LOG"' not in recovery_script or '>>"$STATE_LOG" 2>&1 &' not in recovery_script:
    problems.append("integration_state_recovery.sh deve truncar o log uma vez e usar O_APPEND desde o primeiro Estado.")
if re.search(r'(?m)^\s*>"\$STATE_LOG"\s+2>&1\s*&', recovery_script):
    problems.append("integration_state_recovery.sh ainda inicia a primeira geração sem O_APPEND.")


# Helper functions referenced by integration scripts must be defined locally
# or provided by the explicitly sourced shared helper file. This prevents a
# runtime "wait_for_text: not found" after other expensive scenarios passed.
helper_file = root / "tests/test_helpers.sh"
helper_text = helper_file.read_text(encoding="utf-8") if helper_file.exists() else ""
shared_helpers = ("allocate_tcp_port", "wait_for_text", "wait_for_text_after_line")
for helper_name in shared_helpers:
    if not re.search(rf"(?m)^\s*{helper_name}\s*\(\)\s*\{{", helper_text):
        problems.append(f"tests/test_helpers.sh não define {helper_name}().")

for path in integration_files:
    script = path.read_text(encoding="utf-8")
    sources_shared = '. "$ROOT/tests/test_helpers.sh"' in script or ". '$ROOT/tests/test_helpers.sh'" in script
    for helper_name in shared_helpers:
        called = bool(re.search(rf"\b{helper_name}\s+\"?[^\n]*", script))
        defined_local = bool(re.search(
            rf"(?m)^\s*{helper_name}\s*\(\)\s*\{{", script
        ))
        if called and not defined_local and not sources_shared:
            problems.append(
                f"{path.name} usa {helper_name}() sem defini-la nem importar test_helpers.sh."
            )

if "sh tests/test_helpers_unit.sh" not in makefile:
    problems.append("Makefile não executa o teste unitário dos helpers compartilhados.")

if "python3 tests/integration_federation_deadline_recovery.py" not in makefile:
    problems.append("Makefile não executa a regressão de recuperação da Federação após deadline vencido.")
if not (root / "tests/seed_expired_federation.c").is_file():
    problems.append("Fixture C do diário da Federação com prazo vencido está ausente.")

if "python3 tests/check_integration_oracles.py" not in makefile:
    problems.append("Makefile não executa o guard de expectativas antes da integração.")

if problems:
    print("CHECK_INTEGRATION_ORACLES: FALHOU", file=sys.stderr)
    for item in problems:
        print(f"- {item}", file=sys.stderr)
    raise SystemExit(1)

print(f"check_integration_oracles: OK ({len(integration_files)} scripts verificados; mensagens e layout alinhados ao código)")
