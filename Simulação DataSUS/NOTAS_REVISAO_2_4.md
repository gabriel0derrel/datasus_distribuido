# Revisão 2.4 — correção do helper de espera da integração

## Falha reproduzida na Revisão 2.3

A execução real no WSL de 11/12/2026 concluiu os testes de atendimento próprio, integração local e origem não cadastrada, mas parou em `integration_debt_limit.sh` com:

```text
tests/integration_debt_limit.sh: 70: wait_for_text: not found
```

A causa foi uma inconsistência entre scripts: `integration_debt_limit.sh` importava `tests/test_helpers.sh`, mas o helper compartilhado definia apenas `allocate_tcp_port()`. O próprio teste chamava `wait_for_text()` sem defini-la localmente.

## Correções

- `tests/test_helpers.sh`: adicionada implementação POSIX de `wait_for_text()` com arquivo ainda inexistente permitido durante a inicialização.
- `tests/test_helpers_unit.sh`: teste positivo, negativo e de alocação de porta para os helpers compartilhados.
- `Makefile`: o teste de helpers é executado no preflight `check-test-oracles`, antes de iniciar os cenários RPC.
- `tests/check_integration_oracles.py`: agora verifica que helpers usados pelos scripts estão definidos localmente ou fornecidos pelo helper compartilhado.
- `tests/validar_wsl.sh`: normaliza os timestamps da árvore extraída antes do build limpo, evitando avisos de `Clock skew detected` causados pelos timestamps DOS do ZIP em WSL. A normalização modifica somente metadados de data, não o conteúdo nem os hashes.

## Validação nesta estação

Serão executados compilação estrita, os cinco testes C, o teste de helpers, o guard estático, o teste TCP da Federação, análise estática e sanitizadores. Esta estação não tem `rpcbind`/`rpcinfo`; a suíte ONC RPC completa continua pendente da execução no WSL.

**Status:** correção do erro de helper incluída; ainda não declarar homologação integral nem aprovação da suíte RPC até a execução completa no WSL.
