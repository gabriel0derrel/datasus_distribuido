> Documento histórico da Revisão 2.2. Para a distribuição atual, consulte `NOTAS_REVISAO_2_3.md`.

# Revisão 2.2 — correção do teste de atendimento no próprio Município

Esta revisão corrige o oráculo do teste `tests/integration_own_municipality.sh`.

## Erro corrigido

A revisão anterior esperava que o Estado processasse por RPC um atendimento cujo usuário pertence ao próprio Município. A implementação registra corretamente esse atendimento como local, decrementa o estoque e não cria reserva pendente nem transação RPC.

O teste agora exige:

- consumo local exatamente de uma consulta;
- estoque persistido de consultas igual a 49 no snapshot inicial de 50;
- ausência de reserva pendente para esse atendimento.

Os testes de RPC remoto, idempotência e CRC continuam sendo executados pelo mesmo cenário, usando o Município 291 e os clientes RPC dedicados.

## Escopo e limitações da validação desta revisão

A correção acima é no teste de integração; não representa, por si só, homologação integral de todos os requisitos da especificação. A integração ONC RPC deve ser executada em WSL/Linux com `rpcbind` ativo. Os ensaios cronometrados de 240 e 300 segundos e a recuperação dos snapshots antigos da Federação/Estado permanecem sujeitos à validação específica.
