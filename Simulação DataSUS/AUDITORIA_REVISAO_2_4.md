# Auditoria da Revisão 2.4

## Incidente corrigido

Na execução real da Revisão 2.3 no WSL, os cenários iniciais passaram até `integration_state_recovery.sh`. O primeiro bloqueio foi em `integration_debt_limit.sh`:

```text
tests/integration_debt_limit.sh: 70: wait_for_text: not found
ERRO: Estado 31 não iniciou.
make: *** [Makefile:95: integration] Error 1
```

A causa estava confirmada no código: `integration_debt_limit.sh` importava `tests/test_helpers.sh`, mas esse helper definia apenas `allocate_tcp_port()`. O teste chamava `wait_for_text()` sem definição local.

## Correções da Revisão 2.4

- `tests/test_helpers.sh`: adicionada a função POSIX `wait_for_text()`, que suporta arquivos de log ainda não criados durante a inicialização.
- `tests/test_helpers_unit.sh`: novo teste que verifica espera positiva, timeout para texto ausente e alocação de porta TCP.
- `Makefile`: o preflight `check-test-oracles` executa o teste unitário dos helpers antes de iniciar os cenários RPC.
- `tests/check_integration_oracles.py`: verifica se os helpers compartilhados usados pelos scripts estão definidos localmente ou importados do helper comum. Foi realizado um teste negativo removendo temporariamente `wait_for_text()`; o guard detectou a ausência como esperado.
- `tests/validar_wsl.sh`: normaliza mtimes dos arquivos extraídos antes do build limpo, para evitar o `Clock skew detected` causado por timestamps futuros do ZIP no WSL. A normalização altera metadados de tempo, não o conteúdo dos arquivos nem os hashes SHA-256.
- Guias e caminhos de execução atualizados para a pasta `simulacro-datasus-revisao2_4`.
- Nenhum fonte C de produção foi alterado em relação à Revisão 2.3.

## Validações executadas nesta estação

| Verificação | Resultado |
|---|---|
| Compilação C11 estrita com `-Wall -Wextra -Wpedantic -Werror` | Aprovada |
| Cinco testes C (`make test`) | 5/5 aprovados |
| Compilação dos dois clientes de teste RPC | Aprovada |
| `check_integration_oracles.py` | Aprovado; 11 scripts verificados |
| Teste unitário dos helpers compartilhados | Aprovado |
| Teste TCP da Federação | Aprovado |
| Sintaxe dos scripts Shell e Python | Aprovada |
| ASan/UBSan nos cinco testes C | Aprovados, sem diagnóstico |
| Clang Static Analyzer nos oito fontes C centrais | Sem diagnósticos |
| GCC `-fanalyzer` nos oito fontes C centrais | Sem diagnósticos |
| Teste negativo do guard (helper removido temporariamente) | Guard detectou a ausência |
| Normalização de um timestamp artificialmente futuro | Aprovada |
| Extração e manifesto do ZIP | Verificados após empacotamento |

Os resultados foram preservados em `evidencias/validacao/revisao-2_4-validacao-local.log`, `revisao-2_4-sanitizadores.log`, `revisao-2_4-clang-analyzer.log`, `revisao-2_4-gcc-fanalyzer.log` e `revisao-2_4-analisadores-resumo.txt`.

## Não executado / ainda pendente

Esta estação de empacotamento não tem `rpcbind`/`rpcinfo`. Portanto, não executou a suíte ONC RPC completa após a correção. A integração em WSL — incluindo `integration_debt_limit.sh` e `integration_debt_recovery.sh` — ainda precisa ser executada para revelar eventuais falhas seguintes. Também continuam pendentes os ensaios reais de 240/300 segundos e as migrações dos snapshots antigos de Estado/Federação.

**Status:** a falha objetiva `wait_for_text: not found` foi corrigida e protegida por teste/guard; pacote pronto para nova execução da bateria no WSL. Não é homologação integral do PDF.
