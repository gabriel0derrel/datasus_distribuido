# Revisão 2.3 — auditoria dos testes de integração

## Problema encontrado na Revisão 2.2

A primeira correção resolveu apenas `integration_own_municipality.sh`. Outros testes ainda usavam mensagens do formato anterior (`consulta realizada`, `vacina realizada`, `sincronizada`) e dois testes de dívidas ainda supunham um teto legado de 255 entradas armazenadas em `uint8_t`.

## Correções nesta revisão

- `integration_local.sh`: confirma as transações intra/interestadual pelos IDs 13/19 e pelas mensagens atuais `registrada`/`confirmada`.
- `integration_state_recovery.sh`: valida reserva pendente sem decremento prematuro; o estoque passa de 50 para 49 somente após o ACK definitivo.
- `integration_unregistered_origin.sh`: valida o atendimento RPC confirmado e lê o contador `int32_t` no offset `8 + 61*4`.
- `integration_csv_live_append.sh`: verifica separadamente as confirmações das duas transações criadas pelo CSV.
- `integration_debt_limit.sh`: passa a comprovar que 256 dívidas são armazenadas sem truncamento em `int32_t`, e que as 256 operações são confirmadas.
- `integration_debt_recovery.sh`: passa a executar o ciclo real de dois Estados com 256 dívidas, verificar cotas 244/756, a obrigação de 206 consultas do Município devedor e a zeragem do acumulador após conclusão.
- `check_integration_oracles.py`: adiciona uma barreira estática contra o retorno das mensagens e premissas binárias obsoletas e exige as asserções centrais dos sete cenários críticos. O alvo `make integration` executa essa barreira antes de iniciar os testes RPC.

## Validação no ambiente de empacotamento

- Compilação C11 estrita com `-Werror`: aprovada.
- Cinco testes unitários: aprovados.
- Compilação dos clientes RPC de CRC e idempotência: aprovada.
- Teste TCP da Federação: aprovado.
- Sintaxe dos scripts Shell e do teste Python: aprovada.
- `check_integration_oracles.py`: executado antes da integração.

## Limitações explicitamente não comprovadas

O ambiente de empacotamento não tem `rpcbind`/`rpcinfo`; portanto, não foi possível executar a suíte ONC RPC de ponta a ponta nesta estacao. Os cenários completos devem ser executados no WSL com `rpcbind` ativo. Os ensaios cronometrados de 240 e 300 segundos e as migrações de snapshots legados de Estado/Federação também permanecem pendentes. Esta revisão não é declarada homologação integral do PDF.


## Revisão final dos oráculos antes do empacotamento

Após a primeira auditoria em lote, foi feita uma segunda revisão dos 11 scripts de integração. Essa revisão removeu o último helper legado `read_byte_at_offset` de `integration_unregistered_origin.sh` e fortaleceu `check_integration_oracles.py` para exigir exatamente os 11 cenários esperados e confirmar que cada um está efetivamente listado no alvo `make integration`. A barreira também rejeita leitores de snapshot por byte isolado nos testes de integração, evitando regressão ao layout estadual `int32_t[64]`.

A cópia que será distribuída passou novamente por: compilação estrita C11 com `-Werror`; cinco testes unitários; compilação dos clientes de teste RPC; protocolo TCP da Federação; sintaxe Shell/Python; guard dos 11 oráculos; ASan/UBSan nos cinco testes unitários; Clang Static Analyzer e GCC `-fanalyzer` nos oito fontes centrais.

Os resultados detalhados estão em `evidencias/validacao/revisao-2_3-validacao-estacao-empacotamento.log`, `revisao-2_3-sanitizadores.log` e `revisao-2_3-analisadores-estaticos.log`.

A integração ONC RPC real não foi executada no ambiente de empacotamento porque ele não contém `rpcbind`/`rpcinfo`. Ela continua obrigatória no WSL do usuário, assim como os ensaios cronometrados de 240 e 300 segundos e as fixtures de migração dos snapshots antigos de Estado/Federação. A ausência dessas execuções não é tratada como aprovação.
