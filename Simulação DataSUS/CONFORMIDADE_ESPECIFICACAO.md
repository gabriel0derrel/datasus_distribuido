# Auditoria requisito por requisito — Revisão 2.7.8

**Documento de referência:** Especificação do Trabalho, 26 páginas, conforme o texto enviado pelo usuário.

**Escopo da implementação:** inspeção dos fontes efetivamente incluídos no pacote e correção do caso de reservas pendentes que atravessam a passagem mensal, introduzida na Revisão 2.7.5. As Revisões 2.7.6 e 2.7.7 corrigiram oráculos assíncronos de recuperação; a Revisão 2.7.8 acrescenta a barreira que faltava no ensaio de 240 segundos, aguardando a conclusão durável de cada Estado antes de contar confirmações municipais. As revisões anteriores permanecem registradas em seus documentos de histórico.

## Resultado executivo

A implementação foi inspecionada contra as seções Visão Geral e 1 a 6. As estruturas, os fluxos de domínio, a persistência e as mensagens descritas estão presentes nos fontes. Na Revisão 2.7.5 foi corrigida uma falha concreta na fronteira mensal: uma transação reservada antes do repasse poderia continuar pendente quando a nova cota livre recebida fosse zero; após confirmação do Estado, o Município não tinha unidade no campo de estoque disponível para concluir o commit. A regra agora mantém as reservas dentro do total não consumido e separa a nova cota livre das unidades comprometidas.

**Resultado da implementação em código:** requisitos implementados conforme a inspeção e os testes locais listados nesta auditoria.

**Resultado da homologação operacional:** APROVADA no WSL em 11/12/2026, às 14:59:49 (-03:00), pela execução integral de `tests/validar_homologacao_completa_wsl.sh`. O log consolidado registrado pelo ambiente de execução foi `evidencias/validacao/homologacao-completa-wsl-20261211T174717Z.log`. O pacote de evidências WSL foi gerado separadamente pelo usuário em `evidencias-homologacao-2_7_8-20261211T150023.tar.gz`.

## Matriz de conformidade

| Local na especificação | Requisito | Implementação verificada | Resultado |
|---|---|---|---|
| Visão Geral | C/POSIX em Linux/WSL e três níveis de processos | Fontes C11/POSIX; processos Federação e Estado; Estado cria dez Municípios filhos por `fork()` | Implementado |
| Visão Geral | RPC Município–Estado; sockets Estado–Federação | TI-RPC/libtirpc em `common/datasus_rpc.x`, `common/rpc_service.c`; TCP em `common/protocol.c` e `federacao/federacao.c`/`estado/estado.c` | Implementado e validado com RPC real na homologação integral do WSL. |
| Visão Geral | CRC32 em cada requisição/mensagem e verificação no receptor | CRC em estruturas XDR de requisições/respostas e em frames TCP; funções receptoras validam antes de executar a operação | Implementado |
| Visão Geral | ID `uint64_t` `[46/5/13]` e extração bitwise | `include/common/model.h`: construção, extração dos campos e validação dos limites | Implementado |
| Visão Geral | Município global único, nunca ID local em registros/mensagens | `include/common/municipality_config.h`: tabela 32×10, validação de unicidade/13 bits e busca de Estado/índice pelo ID global | Implementado |
| Visão Geral | Serviços 0/1; máximo 32 Estados e 10 Municípios/Estado | Constantes e validações em `include/common/model.h` e configuração municipal | Implementado |
| Visão Geral | Estoque-base 500 por serviço/Estado e 50 por serviço/Município | Constantes de domínio e cálculo do repasse; estoque local persistido por Município | Implementado |
| Visão Geral | Compensação cruzada de Estado e Município | Estado acumula dívida estadual, saldo intraestadual, crédito e débito municipal; Federação consolida e reencaminha dívidas municipais | Implementado |
| Visão Geral | Estoque remanescente não transita e saldo negativo vira obrigação persistente | Cálculos usam bases fixas; saldo negativo gera déficit/obrigação, sem estoque disponível negativo | Implementado |
| §1 | Ciclo mensal a cada 300 s via relógio | Temporizador automático da Federação com cadência ancorada no instante do ciclo | Implementado; temporizador real de 300 s aprovado na homologação integral do WSL. |
| §1 | Prazo de 240 s para Estado retornar, com fase/dados persistidos | Deadline absoluto persistido; timeout de leitura TCP usa tempo restante; Estado ausente fica inativo no ciclo sem apagar dívidas/etapa | Implementado; ensaio real de 240 s aprovado na homologação integral do WSL. |
| §2 | Federação comunica somente com Estados e registra participantes | Registro TCP de Estados e vetor de conexão/estado; máscara de participantes persistida por ciclo | Implementado |
| §2 | Relatório estadual e cálculo por serviço com obrigações municipais anteriores | Recebe vetor 64, registros municipais e totais de obrigações; calcula base 500 + saldo líquido − obrigação anterior | Implementado |
| §2 | Déficit estadual: estoque zero e déficit positivo preservado | Saldo negativo gera cota zero e campo de déficit; não converte dívida em crédito | Implementado |
| §2 | Estado sem movimento também responde relatório zerado | Caminho de relatório envia vetores/coleções vazias quando não há registros | Implementado no protocolo; cenário de execução real coberto no wrapper WSL |
| §2 | Estado inativo não é quitado nem tem dívidas apagadas | Controle mantém participante, etapa e dados; retorno novo reabre a etapa persistida | Implementado |
| §2 | Pilha de dívidas municipais recebidas e agrupadas por Estado/ID global | Pilhas dinâmicas de registros recebidos e agrupados por Estado devedor e Município global | Implementado |
| §2 | Conferência bilateral x soma municipal por credor/devedor/serviço | Validação do diário compara vetor bilateral e somatório municipal por par e serviço antes do repasse | Implementado |
| §2 | Encerra somente após ACK de todos os Estados participantes | Vetor de controle de 32 entradas e condição de finalização baseada nos Estados do ciclo | Implementado |
| §2 | ACK estadual independente da distribuição municipal | Estado persiste a compensação e confirma recebimento à Federação; seus próprios ACKs municipais são controlados em etapa separada | Implementado |
| §2 | Persistência de relatórios, compensações, participantes, ACKs e última fase | Diário binário da Federação atualizado durante transições do ciclo | Implementado |
| §2.1.1 | Vetor de até 32 Estados ativos com conexão/situação | Vetor de Estado e máscara/etapa por participante | Implementado |
| §2.1.2 | Único vetor fixo de dívidas estaduais `[64]` na Federação | `int32_t dividas_estaduais[64]`; posição `2*ID_ESTADO + codigo_servico` | Implementado |
| §2.1.3 | Pilha dinâmica de dívidas interestaduais bilaterais | Pilha com credor, devedor, serviço e quantidade | Implementado |
| §2.1.4 | Pilha dinâmica de dívidas municipais recebidas | Pilha com Estado credor/devedor, Município global e quantidades | Implementado |
| §2.1.5 | Controle de relatório, envio, confirmação e última etapa `[32]` | Vetor de estado por Estado com flags/máscaras e fase registrada | Implementado |
| §2.1.6 | Relação entre relatórios, pilhas, saldo, agrupamento e ACK | Fluxo de coleta, validação, agrupamento, envio e confirmação está implementado na Federação | Implementado |
| §3 | Estados de até 5 bits; 2 processos de Estado no teste; escala até 32 | CLI aceita IDs estaduais no intervalo; os dois Estados são demonstrados no cenário local; capacidade lógica vai a 32 | Implementado |
| §3 | Dívidas intraestaduais em vetor de 20 posições | `int64_t dividas_intraestaduais[20]`, indexado via configuração do ID global | Implementado |
| §3.1.1 | Dívidas interestaduais `[64]` com posição `2*Estado+serviço` | Vetor de 64 entradas com posições próprias não usadas como credor/devedor | Implementado |
| §3.1.2 | Intraestadual positivo/negativo por Município/serviço | Vetor 20 e atualização simétrica de crédito/débito com ID global resolvido na configuração | Implementado |
| §3.1.3 | Créditos interestaduais `[10][2]` | Vetor fixo indexado pelo índice encontrado na configuração do Município global | Implementado |
| §3.1.4 | Pilha de dívidas municipais interestaduais enviadas | Pilha dinâmica com Estado e Município global de origem, quantidades por serviço | Implementado |
| §3.1.5 | Débitos municipais recebidos `[10][2]` | Vetor fixo alimentado pelos débitos agregados remetidos pela Federação | Implementado |
| §3.1.6 | Obrigações municipais pendentes `[10][2]` | Vetor persistido por Município configurado e serviço; saldo restante passa ao ciclo seguinte | Implementado |
| §3.1.7 | Cálculo iterativo em duas passagens, sem tabela de cotas | Primeira passagem calcula totais e confere `Σ estoque_disponível − Σ obrigação_nova = estoque_estadual − déficit`; segunda recalcula e envia de imediato cada Município | Implementado |
| §3.1.8 | FIFO persistente com campos completos; ID transação 13/19 | Fila de pendentes inclui usuário, serviço, Município global solicitante, Estado/Município global de origem, ID e status; sequência persistida | Implementado |
| §3.1.9 | Histórico persistente independente da FIFO, indexado por ID | Histórico separado com índice reconstruível por ID da transação, preserva estados pendente/concluído/rejeitado | Implementado |
| §3.1.10 | Máscaras `uint16_t` separadas para envio e confirmação municipal | Máscaras distintas e persistidas; bit associado à posição do Município na configuração | Implementado |
| §3 | Requisição durante compensação retorna PENDENTE e entra na FIFO | Registro persistente na recepção RPC; trabalhador não processa durante a etapa de compensação; após a etapa processa FIFO | Implementado e validado em integração RPC real na homologação integral do WSL. |
| §3 | Idempotência de retransmissões | Estado consulta histórico antes de enfileirar/contabilizar; retransmissão devolve status existente | Implementado |
| §3 | Persistência de todos os vetores, pilhas, FIFO, histórico, máscaras e etapa | Snapshot e diário binário do Estado atualizados durante as operações e repasse | Implementado |
| §4 | Cada Estado cria dez processos Município com IDs globais únicos | `iniciar_municipios()` usa `fork()` e tabela global configurável; cada processo tem seu próprio ID RPC | Implementado |
| §4 | Município comunica-se somente com seu Estado | Chamadas RPC ao Estado associado; canal de supervisão separado é usado apenas para controle/encerramento de processos | Implementado |
| §4 | Atendimento próprio/intra/interestado | Todos os pedidos seguem transação RPC; origem própria não cria dívida, origem municipal local cria crédito/débito simétrico, origem externa cria dados estaduais e municipais interestaduais | Implementado |
| §4 | Toda solicitação gera ID transacional único 13/19 | Município gera e persiste sequência antes do envio; Estado rejeita duplicação e responde status armazenado | Implementado |
| §4 | Município só decrementa após confirmação definitiva | Reserva antes do envio; status consultado posteriormente; commit decrementa a unidade consumida; rejeição no mesmo ciclo libera a reserva sem consumir estoque | Implementado |
| §4 | Reserva impede uso simultâneo da mesma unidade | Disponibilidade para novas requisições é `estoque_disponivel - estoque_reservado` | Implementado |
| §4 | CSV `user_id,service` como massa de usuários | Consumo incremental com checkpoint de inode/deslocamento; 20 CSVs sintéticos e validados, três classes de origem por arquivo | Implementado |
| §4.1.1 | ID global, Estado, identificador RPC e porta | Configuração do processo municipal e programa RPC derivado do ID global; endereço/porta pelo registro RPC | Implementado |
| §4.1.2 | `int64_t estoque_disponivel[2]` e `estoque_reservado[2]` | Estrutura do snapshot municipal e operações de reserva/commit/rejeição | Implementado |
| §4.1.2 | Aplicar nova cota sem descartar reserva antiga | Disponível = nova cota livre + reservas ainda pendentes; cada pendência registra se atravessou o repasse; commit consome a reserva; rejeição herdada descarta somente a unidade da competência anterior, sem aumentar a cota livre | Implementado nesta revisão |
| §4.1.3 | Pedido inclui ID transação, prestador global, usuário, serviço e CRC | Contrato XDR de pedido e CRC calculado/verificado no servidor RPC | Implementado |
| §4.1.4–4.1.5 | FIFO pendente e histórico persistente separados | Fila de operações pendentes e histórico por ID são estruturas independentes | Implementado |
| §4.1.6 | Arquivo binário próprio por ID global e sequência persistente | `municipio_<ID_GLOBAL>.bin`, snapshot e diário com estoque, reservas, sequência e registros | Implementado |
| §5.1–5.4 | RPC: registro, status pendente, consulta e resultado definitivo | Procedimentos XDR/RPC de registro e consulta, CRC de pedido/resposta e status persistido | Implementado e validado em integração RPC real na homologação integral do WSL. |
| §5.5 | Relatório mensal TCP com vetor, pilha e obrigações | Frame contém Estado remetente, vetor 64, pilha municipal e totais de obrigações por serviço | Implementado |
| §5.6 | Compensação TCP com estoque, déficit e débitos municipais | Frame de repasse inclui Estado, cotas, déficits e registros agregados com Município global | Implementado |
| §5.7 | Atualização de estoque por RPC com ID global, cotas, obrigações e CRC | Procedimento de alocação RPC autenticado por CRC e ciclo, direcionado ao ID global | Implementado e validado em integração RPC real na homologação integral do WSL. |
| §5.8 | Confirmações Estado→Federação e Município→Estado independentes | ACK Estadual à Federação separado das máscaras de recebimento/aplicação municipal; consulta de transação separada | Implementado |
| §6 | Diretórios e arquivos de entrega obrigatórios | `federacao/`, `estado/`, `municipio/`, `common/`, `data/`, `usuarios/`, `Makefile`, `execucao.md` presentes | Implementado |

## Correção da Revisão 2.7.5: reserva atravessando repasse

A falha identificada era a seguinte: uma requisição estava reservada antes do repasse mensal, mas a nova cota livre recebida pelo Município podia ser zero. Ao chegar uma confirmação definitiva para a transação antiga, o contador de estoque disponível podia estar zerado, embora a unidade permanecesse reservada. Isso podia deixar a transação municipal sem commit.

A regra corrigida é:

```text
estoque_disponivel = nova_cota_livre + estoque_reservado
estoque_livre_para_novas_requisicoes = estoque_disponivel - estoque_reservado
```

Assim, a nova cota é o saldo livre e as reservas antigas permanecem dentro do total ainda não consumido. Uma confirmação decrementa `disponível` e `reservado`. Uma rejeição no mesmo ciclo decrementa somente `reservado`; uma rejeição de reserva herdada decrementa também a unidade antiga que havia sido mantida fora da nova cota, mantendo inalterado o saldo livre da competência corrente. O marcador de reserva herdada é persistido no registro pendente. O snapshot é salvo com a invariante `0 <= reservado <= disponível`. Na inicialização, as reservas são reconstruídas a partir da fila persistente e snapshots anteriores inconsistentes são reconciliados e regravados.

## Testes executados nesta estação

- Compilação C11 estrita (`-Wall -Wextra -Wpedantic -Werror`) dos binários, nove testes unitários e utilitários de teste.
- Nove testes unitários: modelo, protocolo, recuperação municipal, índice de histórico, domínio, transações do Estado, migrações do Estado e migrações da Federação.
- `tests/integration_federation_protocol.py`: dois Estados, CRC, pilhas municipais, agregação, estoque, ACK e finalização.
- `tests/integration_federation_deadline_recovery.py`: expiração de prazo em teste controlado, novo registro e retomada.
- `tests/check_integration_oracles.py`: validação estática dos roteiros de integração.
- `tests/check_csv_fixtures.py`: 20 arquivos/60 solicitações sintéticas validados.
- `tests/test_helpers_unit.sh`: helpers de espera e porta efêmera.
- `test_domain`: duas reservas atravessam repasse com cota zero; confirmações sucessivas consomem as reservas; rejeição de reserva herdada não cria cota livre extra; rejeição no mesmo ciclo devolve a unidade à cota corrente.
- `test_municipality_cycle_reservations`: executa a implementação real do Município, grava e recarrega o marcador herdado, e valida commit/rejeição de reserva anterior e rejeição no ciclo corrente.
- `test_municipality_recovery`: snapshot legado com transação pendente e cota zero reconstrói reserva, corrige o total e persiste a recuperação.
- AddressSanitizer + UndefinedBehaviorSanitizer: os nove executáveis unitários foram compilados e executados com detecção de vazamentos; sem erros ou diagnósticos.
- Clang Static Analyzer e GCC `-fanalyzer`: oito fontes C centrais analisados; sem diagnósticos.
- Sintaxe dos 18 scripts shell verificada conforme o interpretador indicado no shebang; os cinco scripts Python passaram em `py_compile`.
- Evidências textuais datadas da compilação/testes e sanitizadores estão em `evidencias/validacao/revisao-2_7_5-*20261211.log`; relatórios dos analisadores estão na mesma pasta.

## Homologação operacional executada no WSL

A execução posterior no WSL confirmou a comunicação RPC real e os ensaios temporais. O wrapper `tests/validar_homologacao_completa_wsl.sh` concluiu com sucesso em 11/12/2026 às 14:59:49 (-03:00), imprimindo `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`. Como o wrapper usa `set -euo pipefail`, o resultado final só é emitido após a conclusão bem-sucedida de todas as etapas: validação rápida completa, ensaio real de indisponibilidade/retorno de 240 segundos, temporizador automático de 300 segundos, análise estática Clang, análise GCC `-fanalyzer` e verificação de ausência de processos residuais.

Log consolidado: `evidencias/validacao/homologacao-completa-wsl-20261211T174717Z.log`. O usuário também gerou o arquivo externo de evidências `evidencias-homologacao-2_7_8-20261211T150023.tar.gz`, que deve acompanhar o ZIP na entrega quando a plataforma aceitar anexos complementares. Não reduzir os tempos reais nem usar `settle` nos ensaios temporais.
