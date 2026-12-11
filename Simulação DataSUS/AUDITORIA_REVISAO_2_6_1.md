# Auditoria requisito por requisito — Revisão 2.6.1

**Base de comparação:** `especificacao_trabalho_claudio(2).pdf`, 26 páginas.

**Escopo:** inspeção do código-fonte e dos testes da Revisão 2.6, correção das divergências encontradas e revalidação da Revisão 2.6.1. A revisão anterior permanece preservada.

## Resultado geral

A inspeção do código confirma a presença das estruturas e dos fluxos exigidos nas seções 2.1, 3.1, 4.1, 5 e 6. Foi corrigida uma falha concreta no fluxo de rejeição de transações: uma rejeição definitiva por `EINVAL`/`ERANGE` removia o pedido da FIFO, mas não avançava a sequência persistente do Município. Isso podia bloquear as requisições seguintes daquele Município. A correção persiste a rejeição no diário, avança o watermark e reconstrói o watermark a partir do histórico terminal durante a inicialização.

**Conformidade do código:** aprovada na inspeção estrutural e nos testes locais descritos abaixo.

**Homologação operacional no WSL:** pendente. Não foi possível executar ONC RPC real, nem os ensaios cronometrados de 240 e 300 segundos nesta estação porque `rpcbind` e `rpcinfo` não estão instalados. Portanto, esta auditoria não declara a execução ponta a ponta homologada.

## Matriz de verificação

| Documento | Requisito verificado | Implementação encontrada | Resultado |
|---|---|---|---|
| Visão Geral | C/POSIX em Linux/WSL; três níveis; RPC Município–Estado; sockets Estado–Federação | Fontes C11/POSIX; processos Federação e Estado; Estado cria dez processos municipais; TI-RPC/libtirpc e TCP | Atendido no código; transporte RPC real pendente no WSL |
| Visão Geral | CRC32 no payload recebido | CRC nos quadros TCP; CRC nos pedidos e respostas RPC de atendimento, consulta, alocação e encerramento, com validação no receptor | Atendido no código; ensaio RPC real pendente |
| Visão Geral | ID de usuário `uint64_t` `[46/5/13]`, extração bitwise e ID municipal global | `make_user_id`, `user_state_id`, `user_municipality_id`; tabela `DATASUS_MUNICIPALITY_GLOBAL_IDS[32][10]`; busca de proprietário/índice e validação de unicidade | Atendido |
| Visão Geral | Serviços 0/1; até 32 Estados e 10 Municípios por Estado; base 500/50 | Constantes `CONSULTA=0`, `VACINA=1`, capacidades e quotas em `model.h` | Atendido |
| §1 | Ciclo a cada 300 s e prazo de retorno de 240 s | Intervalo padrão da Federação, deadline persistido no diário e retomada da fase registrada | Implementado; relógio real de 240/300 s pendente no WSL |
| §2 | Federação comunica-se com Estados, registra participantes e solicita relatórios | Vetor de conexões e máscaras de participantes/relatórios; protocolo TCP | Atendido no código; integração RPC não se aplica |
| §2.1.1 | Vetor de até 32 Estados ativos e conexão/estado | `estado_conectado[32]`, máscara de participantes/inativos e controle por Estado | Atendido |
| §2.1.2 | Único vetor fixo de saldos estaduais da Federação, `int32_t[64]` | `dividas_estaduais[DEBT_TABLE_SIZE]`; posição `2*Estado+serviço` | Atendido |
| §2.1.3 | Pilha dinâmica de dívidas interestaduais bilaterais | `pilha_dividas_interestaduais` com credor, devedor, serviço e quantidade | Atendido |
| §2.1.4 | Pilha dinâmica de dívidas municipais recebidas e agrupamento por Município global | `pilha_dividas_municipais_recebidas` e pilha dinâmica agrupada por Estado devedor/ID global | Atendido |
| §2.1.5 | Controle de relatório, envio, ACK e última etapa para 32 Estados | Vetor `estados[32]`, máscaras e `etapa_estados[32]` | Atendido |
| §2 | Conferência entre dívidas bilaterais e soma das dívidas municipais | `validar_diario_repasse` compara cada par credor/devedor/serviço e valida o agrupamento por ID global | Atendido |
| §2 | Obrigações municipais anteriores, estoque-base 500 e déficit não descartado | Obrigações por serviço entram no saldo; saldo negativo produz estoque disponível zero e déficit persistido | Atendido |
| §2 | Estado inativo não é quitado; ciclo incompleto preservado; ACK de todos os participantes | Diário persistente de participantes, relatórios, compensações, confirmações, inatividade e fase | Atendido no código; retorno real após 240 s pendente |
| §3 | Estado mantém vetor interestadual de 64 posições e intraestadual de 20 | `int32_t dividas[64]`; `int64_t dividas_intraestaduais[20]` | Atendido |
| §3.1.3 | Créditos municipais interestaduais `10×2` | `creditos_interestaduais[10][2]`, indexado pela configuração | Atendido |
| §3.1.4 | Pilha dinâmica de dívidas municipais interestaduais enviadas | Pilha dinâmica de registros com Estado e Município global de origem | Atendido |
| §3.1.5–3.1.6 | Débitos recebidos e obrigações pendentes `10×2` | Vetores separados por Município configurado e serviço | Atendido |
| §3.1.7 | Duas passagens iterativas sem tabela de cotas calculadas | `preparar_cotas` calcula e confere totais; `distribuir_cotas` recalcula e envia Município por Município | Atendido |
| §3.1.8 | FIFO persistida com campos completos | `requisicao_rpc_pendente` guarda transação, Município global solicitante, usuário, serviço, Estado e Município de origem, status e ordem | Atendido |
| §3.1.9 | Histórico separado e consultável por ID | Histórico persistente independente da FIFO, índice hash reconstruível | Atendido |
| §3.1.10 | Máscaras `uint16_t` distintas para envio e confirmação | `municipios_enviados` e `municipios_confirmados` no corte persistente | Atendido |
| §3 | Requisições durante compensação recebem PENDENTE e são processadas depois | RPC registra persistentemente e retorna PENDENTE; trabalhador respeita corte ativo e FIFO | Atendido no código; RPC real pendente no WSL |
| §4 | Dez processos municipais por Estado, criados por `fork`, IDs globais exclusivos | `iniciar_municipios` cria os filhos e resolve cada ID pela tabela de configuração | Atendido |
| §4.1.2 | Estoque disponível/reservado `int64_t[2]`; reserva antes de envio | Estruturas municipais e cálculo de disponibilidade real | Atendido |
| §4 | Commit somente após confirmação definitiva; rejeição libera apenas reserva | `sincronizar_pendentes` consulta status e atualiza estoque/reserva conforme resultado | Atendido no código; RPC real pendente |
| §4.1.4–4.1.5 | FIFO de pendentes e histórico persistente independente | Fila local e registros históricos com índice de consulta | Atendido |
| §4.1.6 | Arquivo binário próprio por ID global, sequência e reservas recuperáveis | `municipio_<ID_GLOBAL>.bin`; sequência persistente e reconstrução de reservas | Atendido |
| §5.1–5.4 | Requisição, ACK inicial pendente, consulta e resultado definitivo | Contratos XDR e procedimentos RPC `REGISTER_SERVICE`/`QUERY_TRANSACTION` | Atendido no código; teste ponta a ponta pendente |
| §5.5–5.6 | Relatório e compensação TCP com campos estaduais e municipais | Frames com ciclo, vetor 64, obrigações, pilhas, estoques, déficit e débitos agrupados | Atendido |
| §5.7–5.8 | Atualização municipal e confirmações independentes | RPC de alocação com ID global, ciclo, estoques, obrigações e ACK; ACK estadual não espera distribuição municipal | Atendido no código; RPC real pendente |
| §6 | Diretórios e arquivos exigidos | `federacao/`, `estado/`, `municipio/`, `common/`, `data/`, `usuarios/`, `Makefile`, `execucao.md` | Atendido |

## Correção incorporada na 2.6.1

1. Uma transação rejeitada por `EINVAL` ou `ERANGE` agora tem status definitivo e remoção da FIFO persistidos no diário.
2. A sequência do Município é avançada após a persistência da rejeição, permitindo que a próxima operação seja processada.
3. Na inicialização, `reconciliar_sequencias_transacoes` reconstrói o watermark usando transações terminais do histórico, cobrindo a interrupção entre o diário e o snapshot principal.
4. `testar_rejeicao_nao_bloqueia_sequencia` força overflow intraestadual, confirma a rejeição, recarrega o diário, reconstrói a sequência e comprova a conclusão da próxima transação.
5. O teste RPC de idempotência usa a tabela de configuração para localizar Município de origem, em vez de inferir a relação por divisão por dez.

## Verificações executadas nesta estação

- Compilação C11 estrita de binários, testes e utilitários com `-Wall -Wextra -Wpedantic -Werror`: aprovada.
- Oito testes unitários: aprovados.
- `integration_federation_protocol.py`: aprovado.
- `integration_federation_deadline_recovery.py`: aprovado.
- `check_integration_oracles.py` e `test_helpers_unit.sh`: aprovados.
- Sintaxe dos scripts shell (respeitando o interpretador indicado no shebang) e `py_compile` dos testes Python: aprovados.
- Oito testes unitários com AddressSanitizer e UndefinedBehaviorSanitizer: aprovados, sem vazamentos ou diagnósticos.
- Clang Static Analyzer nos oito fontes C centrais: sem diagnósticos.
- GCC `-fanalyzer` nos fontes C centrais: sem diagnósticos, executado em chamadas separadas para os módulos de maior custo.

## Limitações que permanecem

Esta estação não possui `rpcbind` nem `rpcinfo`. Portanto, não foram executados aqui os cenários ONC RPC ponta a ponta, o ensaio real de 240 segundos, nem o ciclo automático real de 300 segundos. O pacote inclui os scripts para essa homologação. A conclusão operacional depende de executar `bash tests/validar_homologacao_completa_wsl.sh` no WSL e obter `RESULTADO FINAL DA HOMOLOGACAO: APROVADO` com código de saída zero.
