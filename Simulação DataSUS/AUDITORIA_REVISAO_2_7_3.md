# Auditoria requisito por requisito — Revisão 2.7.3

**Base:** especificação integral do trabalho, 26 páginas.

## Correção que motivou esta revisão

A revisão anterior realizava atendimento do próprio Município com decremento local e `id_operacao=0`. Isso não satisfazia a regra geral de que toda requisição de atendimento deve ter identificador único formado por 13 bits de Município global e 19 bits de sequência persistente.

A implementação agora aplica o mesmo ciclo transacional a todos os atendimentos: reserva persistida antes do envio, ID transacional persistente, registro no Estado, resposta inicial pendente, consulta de situação e decremento somente após confirmação definitiva. Para usuário do próprio Município, o Estado confirma sem criar crédito ou débito intraestadual artificial.

## Matriz resumida de conformidade

| Requisito da especificação | Implementação inspecionada | Situação |
|---|---|---|
| Visão geral: C/POSIX, três níveis, RPC e TCP | Fontes C11/POSIX; processos Federação/Estado/Municípios; TI-RPC e TCP | Implementado; RPC real exige homologação WSL |
| ID usuário 46/5/13 e Município global | `uint64_t`, extração bitwise e tabela global configurável com unicidade/13 bits | Implementado |
| Serviços 0/1, até 32 Estados, 10 Municípios/Estado, bases 500/50 | Constantes e validações do modelo | Implementado |
| Ciclo 300 s e retorno 240 s | Timer ancorado e deadline persistido com timeout TCP absoluto | Código implementado; ensaios reais pendentes |
| Federação: vetor 64, pilhas dinâmicas, controle 32 Estados | Diário atual com vetor estadual 64, pilhas bilateral/municipal/agrupada e controle por Estado | Implementado |
| Federação: consistência bilateral x municipal | Validação por credor/devedor/serviço e Município global | Implementado e coberto em teste TCP |
| Federação: obrigações, déficit, ACK e retomada | Saldo estadual com obrigações, déficit persistido, ACK por Estado e fases duráveis | Implementado; ciclo real pendente |
| Estado: vetores 64, 20 e matrizes 10x2 | Tipos e dimensões definidos nos snapshots atuais | Implementado |
| Estado: pilha de dívidas municipais, FIFO e histórico separado | Pilha dinâmica; fila persistente completa; histórico persistente indexado | Implementado |
| Estado: duas passagens sem tabela de cotas | Primeira passagem valida contabilidade; segunda recalcula e envia | Implementado e coberto em teste unitário |
| Estado: equação contábil e déficit | Soma dos estoques disponíveis menos novas obrigações comparada ao estoque estadual menos déficit | Implementado e coberto em teste unitário |
| Estado: ACK estadual separado dos ACKs municipais | ACK à Federação após persistência do plano; distribuição municipal independente | Implementado em código e teste unitário |
| Município: estoque disponível/reservado, FIFO e histórico | `int64_t[2]`, reservas persistidas, fila e histórico separados | Implementado |
| Município: toda requisição tem ID único e confirmação definitiva | Agora inclusive usuário do próprio Município usa ID 13/19 e fluxo RPC/status | Implementado em código; integração RPC real pendente |
| Idempotência e persistência | Histórico por ID, sequência persistente, reconciliação após reinício | Implementado e coberto por testes |
| CRC32 em mensagens | CRC nos quadros TCP e nos pedidos/respostas RPC de negócio | Implementado; ensaio RPC real pendente |
| Estrutura de arquivos | Diretórios e arquivos exigidos presentes, com auxiliares adicionais | Implementado |

## Testes repetidos nesta revisão

- `make clean` e compilação estrita de `all test` com C11, `-Wall -Wextra -Wpedantic -Werror`: aprovados.
- Oito testes unitários: aprovados. O teste de recuperação municipal agora verifica que atendimento próprio também recebe ID/seq e permanece na FIFO enquanto o Estado está indisponível.
- `integration_federation_protocol.py`: aprovado.
- `integration_federation_deadline_recovery.py`: aprovado após compilar o fixture `build/seed_expired_federation`.
- `check_integration_oracles.py`: aprovado.
- `test_helpers_unit.sh`: aprovado.

## Pendências de homologação

Esta estação não possui `rpcbind`/`rpcinfo`; portanto, não foi executada a integração ONC RPC real. Também não foram executados nesta revisão os ensaios reais de indisponibilidade/retorno de 240 segundos nem o ciclo automático real de 300 segundos. Não declarar homologação operacional concluída até executar `bash tests/validar_homologacao_completa_wsl.sh` no WSL e obter código zero e `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`.
