# Auditoria consolidada — Revisão 2.7.5

Este relatório acompanha a versão 2.7.5 e consolida a verificação do código-fonte contra a especificação de 26 páginas enviada no trabalho. A matriz detalhada, organizada por seções e itens, está em `CONFORMIDADE_ESPECIFICACAO.md`.

## Conclusão sobre implementação

Na inspeção dos fontes empacotados, todos os requisitos funcionais descritos na Visão Geral e nas seções 1 a 6 foram identificados na implementação. Não há, nesta revisão, uma lacuna de implementação conhecida que tenha sido deixada intencionalmente pendente. As correções desta revisão cobrem especialmente a preservação de reservas municipais que atravessam a passagem mensal, incluindo cota livre zero, e a classificação persistente da reserva para tratar corretamente confirmação ou rejeição após a virada do ciclo.

**Importante:** essa conclusão é sobre presença e consistência da implementação no código, apoiada pelos testes abaixo. Ela não equivale a afirmar que o transporte ONC RPC e os dois prazos reais já foram observados em execução ponta a ponta neste ambiente.

## Itens funcionais auditados

- Identidade: usuário `uint64_t` com layout exato 46/5/13, extração bitwise e IDs municipais globais resolvidos por tabela de configuração, sem depender de IDs locais repetíveis.
- Comunicação: TI-RPC/ONC RPC Município–Estado; TCP Estado–Federação; CRC32 nos contratos RPC/XDR e nos frames TCP, com validação pelo receptor.
- Federação: controle dos 32 Estados, vetor estadual fixo de 64 posições, pilhas dinâmicas de dívidas bilaterais e municipais, consolidação por Estado/ID global, conferência bilateral x municipal, cálculo de estoque/deficit e ACK de todos os participantes.
- Estado: vetores 64, 20 e 10×2; pilhas municipais; cálculo iterativo em duas passagens; FIFO persistente; histórico independente indexado; sequência transacional 13/19; máscaras separadas de envio e confirmação.
- Município: dez processos por Estado via `fork()`, serviço RPC único por ID global, CSV, reserva antes do envio, ACK inicial pendente, consulta de situação, commit somente após confirmação definitiva, rejeição com liberação correta da reserva, histórico persistente e arquivo binário próprio.
- Persistência: dados, filas, históricos, sequência, reservas, estados das compensações e etapas de retomada são mantidos em arquivos binários e possuem rotinas de recuperação/migração.
- Passagem mensal: temporizador de 300 segundos, prazo persistido de 240 segundos e retomada pela última fase registrada.
- Entrega: diretórios e arquivos exigidos no item 6, Makefile, instruções de execução, massas CSV e scripts de validação presentes.

## Evidências executadas em 11/12/2026

| Verificação | Resultado |
|---|---|
| Compilação C11 estrita de Federação, Estado, testes e utilitários com `-Wall -Wextra -Wpedantic -Werror` | Aprovada |
| Nove executáveis unitários | Aprovados |
| Integração TCP multiestado da Federação | Aprovada |
| Recuperação de prazo/ciclo em integração controlada | Aprovada |
| Oráculos dos 13 roteiros de integração | Aprovados |
| 20 CSVs com 60 solicitações sintéticas válidas | Aprovados |
| AddressSanitizer e UndefinedBehaviorSanitizer nos nove testes | Aprovados, sem vazamentos/diagnósticos |
| Clang Static Analyzer e GCC `-fanalyzer` nos oito fontes C centrais | Sem diagnósticos |
| Sintaxe de 18 scripts shell e cinco scripts Python | Aprovada |

As saídas completas e datadas estão em `evidencias/validacao/`. O manifesto `MANIFEST_SHA256.txt` lista os hashes de todos os arquivos do pacote, exceto o próprio manifesto.

## Limite que permanece sem comprovação neste ambiente

Os executáveis `rpcbind` e `rpcinfo` não estão instalados nesta estação. Por isso, não foi possível executar a integração real ONC RPC nem observar o temporizador real de 240 segundos e o ciclo automático real de 300 segundos. Os testes locais verificam a lógica, persistência, recuperação e TCP, mas não substituem esses três ensaios de integração/tempo real.

Para fechar a homologação operacional, no WSL com `rpcbind` ativo, execute `bash tests/validar_homologacao_completa_wsl.sh`. O critério é código de saída zero e a mensagem `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`. Não reduza os tempos dos ensaios reais.

## Arquivos desta versão

- `CONFORMIDADE_ESPECIFICACAO.md`: matriz requisito por requisito.
- `PLANO_DE_TESTES.md`: comandos e critérios de aceitação.
- `execucao.md`: instalação, execução e recuperação.
- `evidencias/validacao/`: saídas observadas dos testes e analisadores.
