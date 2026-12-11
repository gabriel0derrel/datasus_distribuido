# Auditoria — Revisão 2.7.7

## Escopo

Esta revisão corrige os testes de recuperação mensal da Revisão 2.7.6 após os resultados WSL enviados pelo usuário. Os fontes C de produção (`federacao/`, `estado/`, `municipio/` e `common/`) não foram alterados nesta revisão. A mudança é nos oráculos e na sincronização dos cenários de integração, sem relaxar os requisitos da especificação.

## Causa identificada

A especificação separa duas confirmações:

1. O Estado confirma à Federação que recebeu e persistiu a compensação estadual.
2. O Estado distribui as cotas aos seus dez Municípios, persiste cada envio e aguarda as confirmações municipais.

O primeiro ACK não significa que a segunda etapa terminou. Os cenários `integration_repass_before_first_allocation.sh`, `integration_repass_after_five.sh` e `integration_repass_lost_municipal_ack.sh` aguardavam a conclusão municipal do Estado 30 e a confirmação final da Federação, mas inspecionavam também snapshots do Estado 31 sem esperar sua conclusão municipal independente. Isso criava uma condição de corrida no teste.

## Correções aplicadas

- Os três cenários de recuperação aguardam explicitamente a mensagem de conclusão municipal durável do Estado 31, além das barreiras já existentes para o Estado 30.
- O cenário anterior à primeira alocação confirma que ambos os Estados criaram exatamente dez processos municipais.
- O mesmo cenário valida, para os vinte Municípios, o identificador de ciclo e as duas cotas integrais (consultas e vacinas) persistidas no snapshot v8.
- O oráculo estático `check_integration_oracles.py` impede a remoção futura da barreira de conclusão do Estado 31 ou das verificações de seus dez processos e cotas.
- Os prazos máximos das esperas são 600 iterações de 100 ms; não se reduz nem se simula o tempo de produção de 240/300 segundos.

## Testes executados nesta estação

- `make clean` e compilação estrita C11 com `-Wall -Wextra -Wpedantic -Werror`: aprovados.
- Nove testes unitários: aprovados.
- `check_csv_fixtures.py`: 20 arquivos e 60 solicitações válidas, aprovado.
- `check_integration_oracles.py`: 13 roteiros, aprovado com as novas barreiras.
- `test_helpers_unit.sh`: aprovado.
- `integration_federation_protocol.py`: aprovado.
- `integration_federation_deadline_recovery.py`: aprovado.
- `python3 -m py_compile tests/*.py`: aprovado.
- Sintaxe Bash/POSIX Shell de todos os scripts: aprovada.

## Limites de validação

Nesta estação não estão disponíveis os executáveis `rpcbind` e `rpcinfo`. Por isso, os cenários ONC RPC ponta a ponta e os ensaios de relógio real de 240 e 300 segundos não foram executados nesta revisão. A suíte de integração completa também não foi executada aqui. Esses ensaios continuam obrigatórios no WSL com `rpcbind` ativo.

**Conclusão:** o defeito do oráculo de recuperação foi corrigido sem alterar a lógica de produção nem retirar verificações. A revisão passa nos testes locais disponíveis, mas não está declarada homologada operacionalmente até que a suíte integral e os ensaios reais de 240/300 segundos terminem com código zero no WSL.
