> **Documento histórico da Revisão 2.** Para os ajustes da suíte de integração na distribuição atual, consulte `AUDITORIA_REVISAO_2_4.md`, `NOTAS_REVISAO_2_4.md` e `AUDITORIA_REVISAO_2_3.md`. Os resultados e limitações abaixo não substituem a auditoria atual.

# Auditoria técnica — Revisão 2

Data da auditoria: 11/12/2026.

## Base e integridade

A revisão parte do ZIP anexado `simulacro-datasus-aed-revisao1-validada-testes-20261211-002337(4).zip`. O original não foi sobrescrito. O código modificado foi mantido em uma cópia de desenvolvimento separada.

## Alterações integradas

- ID de transação `uint32_t` 13/19 e migração de snapshots municipais antigos;
- diário estadual de transações com resposta inicial Pendente, consulta de situação e estado definitivo Processada/Rejeitada;
- ordem de chegada persistida e índice hash de consulta por ID reconstruído no carregamento;
- reserva de estoque municipal reconstruída a partir da fila local persistente;
- CRC32 nos pedidos/respostas RPC de atendimento e alocação, além dos quadros TCP;
- vetor estadual `int32_t[64]`, dívidas municipais globais, obrigações anteriores, créditos e débitos municipais;
- agregação de dívidas municipais na Federação, conferência com o vetor estadual e envio de cotas, déficit e débitos consolidados;
- validação contábil municipal antes do envio das novas cotas;
- máscaras distintas de envio e confirmação municipal;
- deadline de retorno de Estado de 240 segundos persistido no diário da Federação;
- correção do atendimento cujo usuário pertence ao próprio Município: consome o estoque após confirmação, sem gerar compensação intraestadual indevida;
- teste de unidade adicional para o fluxo interno do Estado: atendimento próprio, operações intra/interestaduais, idempotência, consulta de status e fila FIFO durante corte.

## Resultados reproduzidos nesta estação

| Verificação | Resultado |
|---|---|
| Compilação C11 estrita (`-Wall -Wextra -Wpedantic -Werror`) | Aprovada |
| `test_model` | Aprovado |
| `test_protocol` | Aprovado |
| `test_municipality_recovery` | Aprovado |
| `test_domain` | Aprovado |
| `test_state_transactions` | Aprovado |
| `integration_federation_protocol.py` | Aprovado |
| Clang Static Analyzer nos oito fontes C centrais | Sem diagnósticos |
| GCC `-fanalyzer` nos oito fontes C centrais | Sem diagnósticos |
| ASan/UBSan nos cinco testes unitários | Aprovado |
| `sh -n` nos scripts POSIX e `bash -n` no validador Bash | Aprovado |
| `py_compile` no teste Python de Federação | Aprovado |
| `test_rpc_bad_crc` e `test_rpc_idempotency` | Compilados; execução depende de instâncias RPC reais |
| `integration_own_municipality.sh` | Incluído; sintaxe validada; execução ONC RPC pendente no WSL |
| `make integration` | Bloqueado nesta estação: `rpcinfo`/`rpcbind` ausentes |

## Limitações declaradas

1. Os testes ONC RPC ponta a ponta não foram executados nesta estação. A bateria completa está incluída e pode ser executada no WSL com `bash tests/validar_wsl.sh`.
2. O deadline de 240 segundos é persistido e usado para marcar o Estado como inativo. Se a ausência do relatório impedir conferir o conjunto de dívidas, o repasse inteiro permanece pendente, sem liquidar dívidas desconhecidas. Não foi demonstrado o retorno real após os quatro minutos completos.
3. O intervalo padrão de 300 segundos está configurado, mas não houve espera cronometrada de cinco minutos nesta estação.
4. As migrações de snapshots municipais foram exercitadas em teste unitário; as migrações estaduais e do diário da Federação ainda requerem ensaio controlado com fixtures anteriores no WSL.
5. Compilação, analisadores e testes executados não demonstram ausência absoluta de bugs. A homologação deve depender do log de `make integration` no WSL e dos ensaios de tempo real.
