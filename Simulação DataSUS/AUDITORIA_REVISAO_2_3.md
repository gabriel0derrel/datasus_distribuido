# Auditoria da Revisão 2.3

## Objetivo

Corrigir em lote a suíte de integração da Revisão 2.2. A análise mostrou que o primeiro oráculo havia sido corrigido, mas vários outros continuavam incompatíveis com as mensagens, os status e os formatos persistidos atuais do programa.

## Resultado da revisão estática dos oráculos

Foram revisados os 11 scripts de integração Shell, o teste TCP Python, o `Makefile` e o validador WSL. Uma segunda verificação reforçou `check_integration_oracles.py`: agora exige o conjunto exato dos 11 scripts esperados, confirma que cada um está ligado ao alvo `make integration` e bloqueia leitores antigos de snapshot por byte isolado. As correções desta versão incluem os seguintes pontos:

1. Log municipal atual: `consulta/vacina registrada para o usuário ...`.
2. Resultado RPC definitivo: `operação <id> confirmada; saldo disponível: ...; restam ... pendente(s).`
3. Atendimento do próprio Município: consumo local, sem reserva/RPC.
4. Atendimento remoto pendente: estoque disponível não é decrementado enquanto a solicitação está reservada; após confirmação, é decrementado.
5. Snapshot estadual atual: após os 8 bytes do cabeçalho, `dividas[64]` é um vetor `int32_t`; o índice 60 (Estado 30/consulta) começa no offset 248 e o índice 61 (Estado 30/vacina) no offset 252.
6. As dívidas acima de 255 não são rejeitadas por um limite artificial: os novos testes verificam armazenamento e liquidação de 256 consultas.
7. O teste de dívida/compensação verifica cotas estaduais 244/756, crédito municipal e obrigação municipal de 206, de acordo com a base fixa de 50 e a dívida de 256.
8. O guard estático agora exige as asserções essenciais dos cenários de atendimento próprio, intra/interestadual, recuperação, origem não cadastrada, append CSV e dívidas acima de 255. Assim, não basta remover a mensagem antiga para fazer o guard passar.

## Testes executados nesta estação

- `make clean` e compilação estrita C11 com `-Wall -Wextra -Wpedantic -Werror`: aprovadas.
- `make test`: cinco testes unitários aprovados.
- `build/test_rpc_bad_crc` e `build/test_rpc_idempotency`: compilados.
- `python3 tests/integration_federation_protocol.py`: aprovado.
- Sintaxe dos scripts Shell: aprovada.
- `python3 -m py_compile tests/integration_federation_protocol.py`: aprovado.
- `python3 tests/check_integration_oracles.py`: aprovado; verifica os 11 scripts de integração, strings obsoletas, offsets do snapshot e asserções essenciais dos sete cenários críticos.
- Última repetição limpa após a renomeação da pasta: `evidencias/validacao/revisao-2_3-final-check-20261211T110417Z.log`.

## Não executado nesta estação

A estação de empacotamento não possui `rpcbind` nem `rpcinfo`. Por isso, os cenários reais ONC RPC não foram executados aqui. É obrigatório executar `if bash tests/validar_wsl.sh; then ...; else ...; fi` no WSL e revisar o log completo. O ensaio real do ciclo de 300 segundos, o prazo de 240 segundos e migrações controladas dos snapshots antigos de Estado/Federação ainda precisam de evidência própria.

**Status:** pacote Revisão 2.3 reconstruído, com oráculos revisados em lote e guard estático reforçado; pronto para validação ONC RPC no WSL. Não declarado como homologação integral da especificação.


## Revalidação final da árvore empacotada

A árvore de origem da distribuição foi novamente verificada após a revisão final dos oráculos. Os resultados detalhados foram preservados em `evidencias/validacao/`.

- Guard estático: 11/11 scripts identificados, nenhuma expectativa antiga detectada.
- Sintaxe de todos os scripts Shell e módulos Python: aprovada.
- Compilação estrita C11 com `-Werror`: aprovada.
- Cinco testes unitários: 5/5 aprovados.
- Compilação dos dois clientes de teste RPC: aprovada.
- Integração TCP Federação: aprovada.
- ASan/UBSan: cinco testes unitários aprovados sem diagnóstico.
- Clang Static Analyzer e GCC `-fanalyzer`: oito fontes centrais analisados sem diagnóstico.
- Integração ONC RPC: não executada neste ambiente sem `rpcbind`/`rpcinfo`; precisa ser executada no WSL.

A revisão corrige os oráculos e não modifica os fontes C de produção em relação à Revisão 2.2. Ela não é declarada como homologação integral do PDF.
