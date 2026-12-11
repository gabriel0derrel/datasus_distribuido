# Notas de versão — Revisões 2.x

## Mudanças relevantes

- Transações migradas para `uint32_t`: 13 bits de Município global e 19 bits de sequência monotônica persistente.
- Persistência municipal versionada para estoque disponível, sequência, registros e fila pendente; migração de formatos anteriores inclui IDs legados `uint64_t`.
- RPC estadual passou a oferecer `REGISTER_SERVICE` e `QUERY_TRANSACTION`, com status, identificador, resultado e CRC32 de resposta.
- RPC municipal usa resposta de alocação com ciclo, ID global, aceite e CRC32; o contrato XDR declara o mesmo tipo retornado no fio.
- Diário estadual separado mantém histórico e ordem das transações; índice hash é reconstruído do diário ao iniciar.
- Vetor de dívida estadual passa a `int32_t[64]`; dados municipais e obrigações pendentes são persistidos em estruturas estaduais e em snapshots de corte.
- Federação passou a persistir obrigações, dívida municipal, alocação agrupada, deficit e controle do prazo de retorno de Estado.
- Relatório Estado–Federação transmite dívidas estaduais, totais de obrigações e registros municipais globais.
- Alocação Federação–Estado transmite estoques, déficits e débitos municipais consolidados.
- Cálculo do Estado usa o módulo de domínio e valida a equação contábil antes de distribuir cotas.
- Estado mantém duas máscaras independentes de 16 bits para envio e confirmação dos estoques municipais.
- Teste socket-level da Federação e suíte unitária de domínio foram acrescentados.
- Corrigido o atendimento de usuário pertencente ao próprio Município: o Estado não o rejeita e não cria crédito/débito intraestadual artificial; a operação continua sujeita à confirmação definitiva.
- Incluídos `test_state_transactions` e `integration_own_municipality.sh` para validar atendimento próprio, idempotência, fila durante compensação, CRC e resposta RPC.

## Compatibilidade e migração

Cada processo mantém arquivos próprios no diretório `data`. Não reutilize arquivos de evidência de uma revisão em outra demonstração sem cópia de segurança. O código contém caminhos de migração para versões legadas de Município, Estado e Federação; a migração municipal v3→v6 foi exercitada. Faça os ensaios de migração dos arquivos estaduais/Federação em cópias de fixtures, nunca no único diretório com dados reais.

## Validação

Use `bash tests/validar_wsl.sh`. O status e os testes de tempo real pendentes estão em `CONFORMIDADE_ESPECIFICACAO.md` e `AUDITORIA_TECNICA.md`.

## Revisão 2.1 — correções do pacote e dos guias

- Corrigidos os caminhos de diretório no `execucao.md`, que apontavam para a pasta da Revisão 1.
- Corrigidos os caminhos de extração/cópia no `ROTEIRO_APRESENTACAO_WINDOWS.md` para corresponder ao diretório raiz real do ZIP.
- Incluída auditoria independente dos arquivos desta distribuição. Nenhum código-fonte funcional foi alterado nesta repacotagem; as limitações da Revisão 2 permanecem válidas.


## Revisão 2.2 — correção do cenário de atendimento próprio

- Corrigido `integration_own_municipality.sh`: usuário pertencente ao próprio Município é atendido localmente pelo processo municipal, com decremento direto do estoque, sem reserva pendente e sem chamada RPC.
- O mesmo cenário executa separadamente os clientes RPC para validar idempotência entre Municípios diferentes e rejeição de CRC inválido.
- Atualizadas as descrições de conformidade e os guias para refletir esse fluxo e o diretório real desta distribuição.
- Esta revisão corrige o teste e a documentação; não altera os fontes C. A suíte ONC RPC real e os ensaios de 240/300 segundos continuam necessários no WSL.


## Revisão 2.3 — alinhamento completo dos oráculos de integração

- Corrigidos os testes de integração local, recuperação do Estado, origem não cadastrada e append de CSV para verificarem as mensagens atuais de registro e confirmação RPC definitiva.
- O teste de recuperação municipal agora verifica que o estoque disponível permanece 50 enquanto a solicitação remota está reservada e só cai para 49 após confirmação definitiva.
- Substituídas as antigas premissas de limite `uint8_t`/255 por verificações de persistência de 256 dívidas no vetor `int32_t[64]`, incluindo compensação Federação–Estado, crédito dos Municípios prestadores e obrigação municipal de 206 unidades.
- Incluído `tests/check_integration_oracles.py`, executado pelo alvo `make integration`, para detectar mensagens obsoletas e offsets de snapshot antigos antes de iniciar cenários RPC.
- Nenhum fonte C de produção foi alterado nesta revisão; as alterações corrigem os oráculos de teste e a documentação que estava incompatível com o comportamento atual do código.
- A execução ONC RPC integral e os ensaios cronometrados de 240/300 segundos ainda precisam ser realizados no WSL do usuário.


## Revisão 2.4 — correção e teste dos helpers compartilhados

- Corrigido `tests/test_helpers.sh`: adicionada a função POSIX `wait_for_text()`, utilizada por `integration_debt_limit.sh` e anteriormente ausente.
- Criado `tests/test_helpers_unit.sh`, que verifica os caminhos positivo/negativo de `wait_for_text()` e a alocação de porta TCP.
- O alvo `check-test-oracles` executa o teste de helpers antes da bateria RPC.
- O guard estático verifica que helpers compartilhados invocados pelos scripts estão definidos localmente ou são importados do arquivo comum.
- `tests/validar_wsl.sh` normaliza timestamps dos arquivos extraídos antes de iniciar um build limpo, evitando o aviso de clock skew causado por metadados de tempo do ZIP/WSL; os bytes não são alterados.
- Nenhum fonte C de produção foi alterado. A suíte RPC completa precisa ser reexecutada no WSL; não declarar homologação integral antes dos resultados.


## Revisão 2.5 — distribuição iterativa e homologação temporal

- O Estado não persiste mais a matriz intermediária com as dez cotas municipais calculadas. A primeira passagem calcula e persiste apenas as novas obrigações e os totais contábeis; a segunda recalcula cada Município imediatamente antes do envio RPC.
- Snapshot do Estado promovido para v5; adicionada migração explícita do layout v4 anterior, além dos formatos v1/v2/v3 e arquivos legados.
- Acrescentados fixtures de migração e recarga de snapshots estaduais v1/v2/v3/v4 e do diário da Federação v1/v2/v3, incluindo deadline de retorno e transição de Estado inativo/retornado.
- Acrescentado `integration_state_240s_recovery.sh`: derruba o coordenador de um Estado, conserva os Municípios sobreviventes, verifica o prazo real de 240 segundos, reinicia o Estado e comprova retomada sem duplicar relatórios e confirmações.
- Acrescentado `integration_timer_300s.sh`: comprova ciclo automático de 300 segundos sem comando manual `settle`.
- Acrescentado `validar_homologacao_completa_wsl.sh` para executar, em sequência, suíte rápida/RPC, testes temporais, analisadores estáticos e verificação de processos residuais.
- Os ensaios temporais preservam logs individuais e checksums em `evidencias/validacao/`.

## Revisão 2.5.1 — recuperação após prazo de retorno

- Corrigida a retomada de ciclo quando um Estado retorna após o prazo de 240 segundos. A Federação não tenta mais iniciar uma conexão com o endpoint antigo de um Estado já marcado inativo; aguarda novo `MSG_FED_REGISTER` e só limpa a inatividade após handshake TCP bem-sucedido.
- O deadline vencido é consumido e persistido quando todos os participantes ainda pendentes já estão marcados inativos. O ciclo e seus dados permanecem ativos; deadline zero passa a representar prazo já consumido.
- Uma nova queda de um Estado ainda pendente após seu retorno o marca inativo imediatamente, sem reiniciar a janela de quatro minutos.
- Acrescentado teste unitário para consumo do prazo, persistência, retorno e nova queda. A execução real ONC RPC e os ensaios temporizados de 240/300 segundos ainda precisam ser repetidos no WSL.

- Formalizado o ensaio de recuperação pós-deadline em `tests/integration_federation_deadline_recovery.py`, executado por `make integration` e `make integration-deadline-recovery`; ele complementa, mas não substitui, o teste WSL de 240 segundos reais.


## Revisão 2.5.2 — captura confiável das evidências de recuperação

- Corrigido o ensaio de 240 s: o log do Estado 1 é aberto com `O_APPEND` desde o primeiro processo, pois os processos municipais sobrevivem à queda do coordenador e continuam escrevendo no descritor herdado. Isso evita que o offset compartilhado do descritor antigo sobrescreva mensagens emitidas pelo coordenador reiniciado em uma nova abertura append.
- O Estado libera `stdout`/`stderr` antes de criar filhos e libera as mensagens de inicialização após escrevê-las, evitando que buffers do coordenador sejam herdados e duplicados nos processos municipais.
- A espera pela mensagem de reconexão usa um offset de linha capturado antes do reinício; uma mensagem antiga do primeiro processo não satisfaz mais a verificação do novo handshake.
- Incluído `wait_for_text_after_line()` e testes unitários positivo/negativo para garantir que só mensagens posteriores ao offset sejam aceitas.
- Acrescentado `tests/validar_evidencia_temporal_240s.py` e `make integration-temporal-evidence` para validar, sem repetir o tempo de espera, uma execução WSL real já capturada: prazo, retorno, recebimento das dez cotas municipais, confirmação cumulativa 10/10, conclusão durável, finalização da Federação e hashes.
- O wrapper completo permite reutilizar explicitamente essa evidência com `DATASUS_REUTILIZAR_EVIDENCIA_240S_DIR`; por padrão, continua executando um novo ensaio real de 240 s. O temporizador automático real de 300 s permanece obrigatório.


## Revisão 2.5.3 — oráculo determinístico de sobrevivência municipal

- O cenário `integration_state_recovery.sh` deixa de depender da captura textual da mensagem `Município 301 reconectado`, que concorria com a saída dos processos municipais sobreviventes.
- A recuperação passa a ser verificada por identidade de processo: confirma dez PIDs municipais originais, verifica que continuam vivos após a queda do coordenador e exige que o Estado reiniciado não crie nenhum novo processo filho municipal. A inicialização da nova geração do Estado é delimitada por offset de linha.
- Em caso de falha, o teste preserva o diretório temporário e imprime os PIDs/estados dos processos para permitir diagnóstico sem repetir uma execução sem evidências. Em caso de aprovação, a limpeza normal continua removendo o diretório temporário.
- Nenhum fonte C de produção foi alterado nesta revisão. A validação RPC real do cenário de recuperação continua obrigatória no WSL; a troca do oráculo não equivale a homologação.


## Revisão 2.6 — alinhamento estrutural à especificação

- Reorganizada a árvore funcional para conter diretamente `federacao/`, `estado/`, `municipio/`, `common/`, `data/` e `usuarios/`, além de `Makefile` e `execucao.md`.
- Federação: removidas as matrizes fixas dos dados ativos do diário; a persistência atual utiliza vetor de dívidas estaduais de 64 posições, pilha bilateral, pilha municipal recebida, pilha agrupada e vetor explícito de controle dos 32 Estados. Matrizes antigas permanecem apenas em leitores de migração.
- Acrescentadas validações de consistência entre dívidas municipais, relações bilaterais e vetor estadual; cálculo inclui obrigações anteriores e representa déficit com estoque zero e valor de déficit positivo.
- Estado: estrutura de compensações alinhada aos tipos requeridos (`int64_t[20]`, `int32_t[10][2]`) e pilha dinâmica de dívidas municipais.
- Estado: a fila FIFO passou a persistir registros completos (transação, Município solicitante global, usuário, serviço, Estado/Município de origem, situação e ordem) separadamente do histórico transacional indexado. Arquivo de transações promovido para v3, com migração dos formatos v1/v2.
- Município: snapshot atual conserva `int64_t estoque_disponivel[2]` e `int64_t estoque_reservado[2]`; filas pendentes e histórico continuam persistidos separadamente.
- Corrigida a cobertura CRC32 para o pedido e a resposta RPC de encerramento municipal; todas as mensagens XDR de negócio atuais carregam CRC.
- Acrescentados testes para fila completa e migração v2→v3, controle explícito da Federação, consistência das pilhas e déficit estadual.
- **Estado de validação:** compilação estrita, oito testes unitários, dois testes TCP da Federação, verificador dos 13 roteiros e helpers passaram nesta estação. A homologação ONC RPC e os ensaios de tempo real de 240/300 segundos precisam ser repetidos no WSL para a Revisão 2.6; a homologação anterior da Revisão 2.5.3 não é transferível.


## Revisão 2.6.1 — rejeição transacional sem bloquear sequências

- Corrigido o avanço da sequência persistente do Município quando o Estado rejeita definitivamente uma operação por limite aritmético (`ERANGE`) ou validação de domínio (`EINVAL`). Uma rejeição não deixa as operações seguintes do mesmo Município presas esperando uma sequência que já foi consumida.
- A rejeição e a remoção da FIFO são persistidas no diário de transações antes da atualização do watermark do snapshot. Na inicialização, o Estado reconcilia o watermark com o histórico terminal, recuperando também a janela de interrupção entre os dois arquivos.
- Acrescentado teste que força rejeição por overflow intraestadual, recarrega o diário, reconstrói a sequência e comprova o processamento da transação seguinte.
- O teste de transações agora libera explicitamente as pilhas dinâmicas no encerramento; a suíte ASan/UBSan passou sem vazamentos após essa correção.
- O teste RPC de idempotência deixou de inferir a propriedade municipal por divisão/resto por dez e passou a consultar a tabela global de configuração.
- A Revisão 2.6 original permanece preservada; esta versão é uma nova candidata e ainda exige a homologação ONC RPC/240 s/300 s no WSL.


## Revisão 2.7.2 — conformidade dos IDs, ACKs e prazos

- Substituída a inferência do Estado/índice municipal por divisão/resto por uma tabela única `DATASUS_MUNICIPALITY_GLOBAL_IDS[32][10]`, com busca por ID global e validação de unicidade/13 bits. As migrações legadas convertem os índices antigos para os IDs configurados.
- O Estado agora persiste o plano de compensação e envia o ACK estadual à Federação sem esperar os dez ACKs municipais. A distribuição municipal continua independentemente, com máscaras persistidas e retomada após falha.
- A Federação utiliza conexão TCP com timeout e leitura de quadros por deadline absoluto; um quadro parcial não reinicia a janela global de 240 segundos.
- O ciclo automático de 300 segundos mantém cadência ancorada no relógio inicial, sem acumular o tempo gasto na tentativa anterior.
- Acrescentados testes para timeout absoluto de quadro parcial e para ACK estadual independente da distribuição municipal.
- Compilação estrita, oito testes unitários, integrações TCP da Federação, ASan/UBSan, Clang Static Analyzer e GCC `-fanalyzer` passaram nesta estação.
- `rpcbind`/`rpcinfo` não estão instalados nesta estação; integração ONC RPC real e ensaios cronometrados de 240/300 segundos permanecem pendentes no WSL.


## Revisão 2.7.3 — ID transacional em todos os atendimentos

- Corrigido o fluxo de atendimento do próprio Município: antes, o consumo era feito localmente com `id_operacao=0`, sem cumprir a regra geral de identificador único por requisição.
- Agora todos os atendimentos geram ID `uint32_t` com Município global nos 13 bits superiores e sequência persistente de 19 bits, reservam estoque antes do envio, são registrados no Estado e só decrementam o estoque após confirmação definitiva.
- O Estado mantém a regra contábil: atendimento do próprio Município não gera dívida intraestadual artificial.
- Atualizados os testes de recuperação municipal e o cenário de integração ONC RPC para exigir ID/seq também no atendimento próprio.
- Compilação estrita e oito testes unitários repetidos e aprovados. ONC RPC real e ensaios reais de 240/300 segundos permanecem pendentes no WSL.


## Revisão 2.7.5 — reservas consistentes na virada mensal

- Corrigido o estado municipal quando há transações reservadas ainda pendentes durante a aplicação da nova competência. A cota recebida é o saldo livre; o total disponível é `nova_cota + reservas_pendentes`, mantendo a disponibilidade real igual à nova cota.
- Uma confirmação definitiva consome a unidade disponível e sua reserva. Uma rejeição no ciclo corrente libera somente a reserva; se a reserva atravessou o repasse, descarta a unidade da competência anterior e mantém intacta a nova cota livre.
- O snapshot municipal passou à versão 8 e persiste o marcador de reserva herdada dentro do registro pendente; o carregador migra v7 e marca conservadoramente as pendências antigas quando já havia repasse registrado.
- A recuperação reconstrói reservas pela fila persistente, reconcilia snapshots antigos que trazem cota abaixo do total reservado e persiste o estado reparado.
- O snapshot municipal agora rejeita gravação se `estoque_reservado > estoque_disponivel`.
- Incluídos testes de regressão com transações pendentes atravessando cota mensal zero, confirmação, rejeição de reserva herdada, rejeição no ciclo corrente e persistência/reload do marcador de competência; incluída também recuperação de snapshot legado com cota zero e transação pendente.
- A bateria unitária passou a conter nove executáveis independentes, incluindo `test_municipality_cycle_reservations`.
- Acrescentadas 20 massas CSV de exemplo, uma para cada Município global 0–19 dos Estados 0 e 1, com 60 solicitações sintéticas próprias, intraestaduais e interestaduais, e verificador dedicado.
- Atualizados guia de execução, roteiro de apresentação, plano de testes e matriz de conformidade. A integração ONC RPC real e os ensaios cronometrados de 240/300 segundos continuam dependendo de execução no WSL.


## Revisão 2.7.6 — sincronização do oráculo de integração local

- Corrigido `tests/integration_local.sh`: o teste não presume que o ACK estadual à Federação signifique que os dez Municípios já receberam e aplicaram as novas cotas. Após observar os repasses estaduais, agora aguarda a mensagem de conclusão durável de cada Estado e exige dez confirmações municipais antes de ler os snapshots.
- A leitura das cotas municipais nesse cenário foi ajustada para consumir os campos `int64_t` completos (64 bits), em vez de ler somente os 32 bits inferiores.
- Fortalecido `tests/check_integration_oracles.py` para impedir a regressão: exige a barreira de conclusão municipal antes da leitura dos arquivos persistidos.
- Nenhum fonte C de produção foi alterado nesta revisão; a mudança corrige a sincronização e a precisão do teste. A implementação funcional permanece a da Revisão 2.7.5.
- A homologação RPC completa e os ensaios reais de 240/300 segundos devem ser repetidos nesta revisão; não se declara homologação operacional com base apenas nos testes unitários ou em evidências de revisões anteriores.

## Revisão 2.7.7 — barreiras corretas nos cenários de recuperação municipal

- Corrigida a condição de corrida nos cenários de recuperação antes da primeira alocação, após cinco ACKs municipais e após perda do ACK municipal: agora eles aguardam a conclusão municipal durável de ambos os Estados antes de inspecionar todos os snapshots.
- O ACK Estado→Federação continua sendo tratado conforme a especificação: confirma apenas o recebimento da compensação estadual e não é confundido com a conclusão da distribuição municipal.
- O cenário anterior à primeira alocação agora confirma dez processos municipais em cada Estado e verifica ciclo, consultas e vacinas dos vinte Municípios.
- `check_integration_oracles.py` passou a exigir essas barreiras para impedir regressão.
- Nenhum fonte de produção C foi alterado nesta revisão; nenhum requisito foi removido ou relaxado.
- Compilação estrita, nove testes unitários, CSV, oráculos, helpers, integrações TCP e verificações de sintaxe foram aprovados nesta estação. A integração RPC real e os ensaios reais de 240/300 segundos permanecem pendentes de execução no WSL.


## Revisão 2.7.8 — sincronização do ensaio temporal de 240 segundos

- A evidência WSL da Revisão 2.7.7 passou no verificador independente: ciclo real de 240 segundos, retorno do Estado 1, retomada da fase persistida, dez recebimentos RPC no Estado 1, dez confirmações em cada Estado, persistência dos dois cortes e finalização do ciclo.
- O log de homologação revelou uma condição de corrida no teste: ele aguardava a mensagem `finalizado.` da Federação e, imediatamente depois, contava confirmações municipais. O ACK estadual à Federação não significa que a distribuição RPC interna já terminou.
- `integration_state_240s_recovery.sh` agora espera a mensagem de conclusão durável de cada Estado antes das contagens exatas. As exigências de 10/10 confirmações por Estado, persistência única dos relatórios, prazo real mínimo de 240 segundos e finalização da Federação permanecem.
- `integration_timer_300s.sh` também espera a conclusão durável dos dois Estados antes de contar as confirmações municipais, sem substituir ou reduzir os 300 segundos do temporizador automático.
- `check_integration_oracles.py` protege a ordem das quatro barreiras nos dois ensaios temporais, evitando regressão. Nenhum fonte C de produção foi modificado.
- A mudança corrige o falso negativo do teste; não transforma a evidência da 2.7.7 em homologação da 2.7.8. A nova versão ainda deve passar pela suíte integral e pelos ensaios reais de 240 e 300 segundos no WSL.
