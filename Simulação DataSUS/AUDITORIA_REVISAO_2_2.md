> Documento histórico da Revisão 2.2. Para a distribuição atual, consulte `AUDITORIA_REVISAO_2_3.md`.

# Auditoria da Revisão 2.2

## Escopo da atualização

A Revisão 2.2 corrige o critério do cenário `integration_own_municipality.sh` e alinha a documentação ao comportamento efetivo do código para o atendimento de usuário do próprio Município. Não há alteração nos fontes C nesta revisão.

O erro da Revisão 2.1 era exigir uma mensagem de processamento RPC e liberação de reserva para um atendimento que o processo municipal classifica como local (`remoto == 0`). O código decrementa o estoque no próprio processo municipal, persiste o registro local e não cria entrada na fila de RPC nem reserva. O cenário de integração agora verifica o log de consumo local, o snapshot com 49 consultas e a ausência de reserva pendente. Os testes RPC de CRC e idempotência permanecem separados e usam uma origem de outro Município.

## Verificações executadas nesta revisão

- `sh -n tests/integration_own_municipality.sh`: aprovado.
- Compilação estrita C11 com `-Wall -Wextra -Wpedantic -Werror`: aprovada.
- Cinco testes unitários: aprovados.
- Compilação dos clientes `test_rpc_bad_crc` e `test_rpc_idempotency`: aprovada.
- `tests/integration_federation_protocol.py`: aprovado.
- Sintaxe dos 14 scripts Shell e do teste Python: aprovada.
- Manifesto SHA-256: regenerado para os arquivos desta distribuição e verificado.
- Integridade do ZIP: verificada após criação.

## Limitação importante

O ambiente de empacotamento não tem `rpcinfo`/`rpcbind`; portanto, a integração ONC RPC real não foi executada nesta revisão. Ela precisa ser executada no WSL com `rpcbind` ativo. Os ensaios cronometrados de 240 e 300 segundos e as migrações dos snapshots antigos de Estado/Federação também não são declarados aprovados por esta auditoria.

Esta atualização não é uma homologação integral nem uma garantia de ausência absoluta de defeitos. Ela corrige um falso critério no primeiro teste de integração para que a suíte possa prosseguir e revelar problemas reais.

## Como executar sem fechar o shell interativo

Como algumas sessões do usuário já mantiveram `set -e` ativo, execute validações que podem retornar erro dentro de `if ...; then ...; else ...; fi`. Assim, um código de saída não zero é capturado e não encerra o shell interativo. Os scripts de teste limpam seus próprios processos filhos e diretórios temporários; não devem encerrar o shell pai.
