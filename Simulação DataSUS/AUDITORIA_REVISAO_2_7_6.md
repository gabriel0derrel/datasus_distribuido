# Auditoria — Revisão 2.7.6

## Escopo desta revisão

A Revisão 2.7.6 preserva os fontes de produção da Revisão 2.7.5. A alteração foi motivada pelos resultados reais de homologação WSL enviados em 11/12/2026. A integração ONC RPC chegou a executar o atendimento, receber as confirmações e concluir o repasse estadual, mas `integration_local.sh` verificava os arquivos municipais imediatamente após o ACK estadual à Federação.

A especificação separa explicitamente as duas confirmações: o Estado confirma à Federação somente o recebimento da compensação estadual; a distribuição e as confirmações municipais continuam sob responsabilidade do Estado. Portanto, consultar os snapshots municipais logo após o ACK estadual cria uma condição de corrida no próprio teste.

## Correção aplicada

1. `tests/integration_local.sh` agora aguarda `Estado concluiu duravelmente o ciclo de repasse` nos logs dos dois Estados antes de ler os arquivos binários municipais.
2. O teste exige exatamente dez confirmações municipais de cada Estado.
3. Os valores `int64_t estoque_disponivel[2]` são lidos com `od -tu8` em 8 bytes, nos offsets 8 e 16.
4. `tests/check_integration_oracles.py` exige a barreira de conclusão municipal antes da inspeção dos snapshots, evitando que a condição de corrida retorne.

## Correção de diagnóstico

A causa observada da falha em `integration_local.sh` não era um offset 12/16 incorreto: os offsets 8 e 16 são os campos corretos de consultas e vacinas no snapshot municipal v8. O problema era a leitura prematura, antes da conclusão da distribuição municipal assíncrona. O helper foi adicionalmente ajustado para ler os campos `int64_t` completos.

## Estado de validação

Resultados do WSL enviados pelo usuário para a Revisão 2.7.5:

- Compilação estrita e nove testes unitários: aprovados.
- Verificação dos 20 CSVs/60 solicitações, 13 oráculos e helpers: aprovados.
- Integrações TCP da Federação: aprovadas.
- Ciclo automático de 300 s: aprovado, com 20 confirmações municipais.
- Integração ONC RPC: os cenários de atendimento próprio, CRC e idempotência passaram; `integration_local.sh` falhou no oráculo prematuro de snapshot. Os cenários posteriores do alvo `make integration` não foram executados devido à interrupção no primeiro erro.
- Evidência temporal de 240 s no diretório `revisao2_5-temporal-240s-20261211T164952Z`: o validador aprovou uma execução real de 240 s, retorno, retomada e 20 confirmações. Essa evidência é de uma execução anterior e não comprova a execução mais recente da 2.7.6.
- A execução mais recente informada pelo usuário foi gravada em `revisao2_7_6-temporal-240s-20261211T170740Z`, mas ainda não foi validada nesta auditoria.

**Conclusão:** a falha do teste local foi localizada e corrigida no script de integração; a versão 2.7.6 ainda não pode ser declarada homologada. É necessário executar novamente a suíte RPC no WSL e validar a evidência temporal mais recente de 240 s, além de repetir os testes reais de 240/300 s desta revisão.

## Arquivos importantes

- `CONFORMIDADE_ESPECIFICACAO.md`: matriz requisito por requisito da implementação.
- `PLANO_DE_TESTES.md`: comandos e critérios de aceitação.
- `tests/integration_local.sh`: correção da barreira de sincronização.
- `tests/check_integration_oracles.py`: guarda contra regressão no teste.
