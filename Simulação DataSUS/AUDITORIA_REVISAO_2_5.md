# Auditoria técnica — Revisão 2.5

**Estado:** candidata final de implementação. A validação local foi executada nesta estação; a homologação operacional final ainda depende da execução no WSL do usuário da rotina única `tests/validar_homologacao_completa_wsl.sh`, porque o ambiente desta estação não possui `rpcbind`/`rpcinfo`.

## 1. Alterações funcionais

### Distribuição municipal em duas passagens

A versão anterior persistia no snapshot estadual uma matriz com todas as cotas/estoques municipais já calculados. Isso não correspondia à seção 3.1.7 do PDF, que determina cálculo iterativo e envio sem manter uma tabela intermediária de estoques calculados.

Na Revisão 2.5:

1. A primeira passagem calcula um Município e um serviço por vez, usando saldo intraestadual, crédito interestadual, débito interestadual e obrigação anterior.
2. A primeira passagem acumula somente os totais de disponibilidade/obrigações necessários à conferência e persiste `novas_obrigacoes[10][2]`, os totais estaduais e a etapa do plano.
3. Antes de cada chamada RPC, a segunda passagem recalcula o saldo daquele Município com as mesmas entradas e verifica que a obrigação obtida é igual à obrigação persistida.
4. A conclusão só ocorre após as duas máscaras municipais de envio e confirmação estarem completas.

A estrutura atual `struct corte_mensal` não possui mais o campo `cotas[10][2]`. O layout de snapshot do Estado foi promovido para v5. A migração v4 lê explicitamente o layout antigo que continha a matriz intermediária e migra as entradas, descartando apenas a tabela de saída recalculável. As migrações v1/v2/v3 e os arquivos legados continuam cobertas.

### Migrações

Foram adicionados:

- `tests/test_state_migrations.c`: fixtures de snapshots de Estado v1, v2, v3 e v4, além de arquivos legados; cada fixture é migrada e recarregada no formato atual v5.
- `tests/test_federation_migrations.c`: fixtures do diário da Federação v1, v2 e v3; valida a preservação de fase, participantes, dívidas, alocações e obrigações, a criação do prazo de retorno quando ausente e a recarga do formato atual v4. Também exercita a transição persistida para Estado inativo após o deadline e a transição de retorno.

Esses testes usam fixtures binárias controladas criadas nos próprios testes; não alteram dados de demonstração nem arquivos persistentes do usuário.

### Homologação temporal

Foram adicionados dois cenários automatizados de execução real:

- `tests/integration_state_240s_recovery.sh`: registra dois Estados; encerra abruptamente o coordenador do Estado 1, preserva os processos municipais sobreviventes, inicia a compensação, exige que a Federação registre o Estado como inativo após o prazo real de 240 segundos, reinicia o Estado com o mesmo diretório persistente, verifica o retorno, retomada, ausência de relatórios duplicados e as 20 confirmações municipais.
- `tests/integration_timer_300s.sh`: inicia Federação com `--interval-seconds 300`, registra dois Estados, não envia o comando `settle`, observa 360 segundos e exige exatamente um ciclo automático concluído, dois ACKs estaduais e dez ACKs municipais por Estado.

Os dois scripts preservam logs e `SHA256SUMS.txt` em subdiretórios próprios de `evidencias/validacao/`. A limpeza dos testes identifica os processos por diretórios temporários exclusivos para também encerrar Municípios sobreviventes quando o coordenador for terminado abruptamente.

### Guard de integração e comando único

`tests/check_integration_oracles.py` agora conhece os treze scripts de integração (onze rápidos e dois temporizados), verifica helpers compartilhados e valida fragmentos críticos dos ensaios de 240/300 segundos.

`tests/validar_homologacao_completa_wsl.sh` executa sequencialmente:

1. `tests/validar_wsl.sh` — build estrito, sete testes unitários, guard, CRC/idempotência RPC e os onze cenários rápidos de integração/TCP;
2. `make integration-temporal` — indisponibilidade e retorno após 240 segundos;
3. `make integration-timer-300s` — temporizador automático de 300 segundos;
4. Clang Static Analyzer nos oito fontes C centrais;
5. GCC `-fanalyzer` nos mesmos oito fontes;
6. verificação final de processos `estado`/`federacao` pelo executável real em `/proc`, limitada aos binários desta árvore de build.

O wrapper retorna código zero somente se todas as etapas forem concluídas. Não encurta os tempos reais nem simula o relógio.

## 2. Resultados executados nesta estação

| Verificação | Resultado |
|---|---|
| Compilação limpa C11 com `-Wall -Wextra -Wpedantic -Werror` | Aprovada |
| `test_model` | Aprovado |
| `test_protocol` | Aprovado |
| `test_municipality_recovery` | Aprovado |
| `test_domain` | Aprovado |
| `test_state_transactions`, incluindo cálculo iterativo contábil | Aprovado |
| `test_state_migrations` (v1/v2/v3/v4 e legados) | Aprovado |
| `test_federation_migrations` (v1/v2/v3, deadline, inatividade e retorno) | Aprovado |
| Teste TCP da Federação com dois Estados, CRC, dívidas municipais, agregação e ACKs | Aprovado |
| `integration_federation_deadline_recovery.py`: novo registro após prazo vencido e retomada do ciclo | Aprovado |
| Teste unitário dos helpers | Aprovado |
| Guard dos treze scripts de integração | Aprovado |
| Sintaxe dos scripts Shell e dos testes Python | Aprovada |
| Clang Static Analyzer — oito fontes C centrais | Sem diagnósticos |
| GCC `-fanalyzer` — oito fontes C centrais | Sem diagnósticos |

Os logs locais finais estão preservados em `evidencias/validacao/`:

- `revisao-2_5-validacao-local-final-20261211T120909Z.log` — compilação estrita, sete testes unitários, TCP, helpers, guard, sintaxe e analisadores.
- `revisao-2_5-sanitizadores-final-20261211T120957Z.log` — sete testes repetidos sob ASan/UBSan, incluindo LeakSanitizer.
- `revisao-2_5-analisadores-local-20261211T120319Z.log` — Clang Static Analyzer e GCC `-fanalyzer`.
- `revisao-2_5-testes-auxiliares-local-20261211T120509Z.log` — sintaxe e guard de integração.

## 3. O que ainda depende do WSL de entrega

Esta estação não tem `rpcbind` nem `rpcinfo`, portanto não executou a comunicação ONC RPC real nem os ensaios temporizados de 240 e 300 segundos desta revisão. Os testes estão incluídos, mas a execução real ainda precisa acontecer no ambiente do usuário. A bateria ONC RPC da Revisão 2.4 passou anteriormente no WSL; essa execução anterior não substitui a execução desta Revisão 2.5, pois o fonte do Estado, a versão do snapshot, os testes e o guard mudaram.

O critério operacional final é:

```sh
bash tests/validar_homologacao_completa_wsl.sh
```

Somente após esse comando terminar com `RESULTADO FINAL DA HOMOLOGACAO: APROVADO` e código de saída zero no WSL de entrega será correto afirmar que todos os testes incluídos no pacote passaram naquele ambiente.

## 4. Limites que permanecem explícitos

- A Federação mantém o ciclo pendente quando falta um relatório de Estado necessário à conferência bilateral. Ela não liquida parcialmente dívidas que dependam de dados ainda ausentes; preserva o ciclo e retoma após o retorno do Estado.
- As dívidas municipais são transmitidas como registros variáveis e normalizadas pela pilha dinâmica da camada de domínio. Para acesso/persistência local, os snapshots ainda mantêm uma matriz limitada ao espaço máximo de IDs globais permitido (32 Estados × 10 Municípios × 2 serviços). Essa matriz funciona como índice fixo do espaço de endereçamento, não como lista de tamanho arbitrário. A matriz está documentada na matriz de conformidade para não ocultar essa escolha de representação.
- O diário persistente de transações armazena status e ordem de chegada monotônica; a fila FIFO é a visão das transações pendentes e o histórico inclui também as transações finais. Não há um arquivo físico separado exclusivamente para a fila.
- Uma suíte finita não prova ausência absoluta de defeitos. A aprovação se aplica aos cenários executados, não a estados impossíveis de enumerar.

**Conclusão da auditoria:** os defeitos de implementação e lacunas de cobertura endereçados nesta Revisão 2.5 foram incorporados e passaram nos testes locais listados. A entrega deve permanecer identificada como candidata final até que o wrapper completo seja executado com sucesso no WSL de destino.

## 5. Adendo de correção após a primeira homologação WSL — Revisão 2.5.1

A execução WSL de 11/12/2026 aprovou o marco real de 240 segundos e a persistência do Estado inativo, mas falhou na fase seguinte: o Estado reiniciado não conseguiu concluir o novo registro e o ciclo não retomou. A análise da implementação identificou que a Federação continuava tentando reconectar ao endpoint antigo de um Estado já inativo, ao mesmo tempo em que o deadline vencido mantinha o `poll()` em timeout zero. Essa ordem podia atrasar ou bloquear a aceitação do novo `MSG_FED_REGISTER`.

A correção em `src/federacao/federacao.c` agora faz o seguinte:

1. Estado marcado inativo não é reconectado pela Federação usando o endpoint anterior. O coordenador aguarda o próximo registro explícito do Estado.
2. O handler de registro atualiza o endpoint, realiza o handshake `MSG_FED_HELLO` e, apenas após sucesso, persiste a retirada da máscara de inatividade e registra a mensagem de retorno.
3. Quando todos os Estados ainda pendentes já estão persistidos como inativos após a expiração, o deadline é consumido (`0`) e persistido. A fase, máscara de participantes, relatórios já coletados e dados de compensação permanecem intactos.
4. Se um Estado que já retornou cair novamente antes da conclusão do ciclo, ele volta a ser marcado inativo imediatamente; não recebe uma segunda janela de quatro minutos.
5. Se houver falha ao persistir o consumo do deadline, o laço repete no máximo a cada segundo em vez de operar continuamente com timeout zero.

O loader do diário v4 foi ajustado para aceitar deadline zero somente como estado ativo de ciclo cujo prazo já foi consumido; a estrutura binária não foi alterada e não houve necessidade de nova versão do formato.

### Verificações executadas após a correção

| Verificação | Resultado nesta estação |
|---|---|
| Build limpo com C11, `-Wall -Wextra -Wpedantic -Werror` | Aprovado |
| Sete testes unitários (`make test`) | Aprovados |
| `test_federation_migrations`: inatividade, consumo persistente do prazo, retorno e nova queda | Aprovado |
| `tests/integration_federation_protocol.py` | Aprovado |
| Guard de treze oráculos e teste dos helpers | Aprovados |
| `integration_federation_deadline_recovery.py`, agora integrado a `make integration` | Aprovado; confirma consumo persistido do prazo, novo registro, handshake, retorno e finalização do ciclo |
| Clang Static Analyzer e GCC `-fanalyzer` | Sem diagnósticos no fonte alterado da Federação |

Esta estação não dispõe de `rpcbind`/`rpcinfo`, portanto não foi possível executar aqui a bateria ONC RPC real nem repetir os ensaios temporizados de 240 e 300 segundos. A primeira falha WSL da Revisão 2.5 não deve ser apagada nem tratada como aprovada. A Revisão 2.5.1 permanece candidata para nova homologação completa no WSL:

```sh
bash tests/validar_homologacao_completa_wsl.sh
```

A aprovação final depende de esse comando terminar com código zero, inclusive os dois cenários de tempo real e a verificação de ausência de processos residuais.


## 6. Correção 2.5.2 — descritores herdados na coleta de evidências

A segunda homologação WSL confirmou, no log real da Federação, a inativação aos 240 segundos, o novo registro do Estado 1, a retomada da coleta, a persistência do corte do Estado 1, a distribuição aos dois Estados e a finalização. O log do Estado 1 mostrou os recebimentos RPC de cotas para os Municípios 10–19, um ACK cumulativo `(10/10)` e a mensagem de conclusão durável. A asserção anterior falhou porque esperava dez mensagens individuais `Estado 1 confirmou Município` no mesmo arquivo, embora as escritas pudessem ser sobrescritas pelo uso de descritores herdados.

**Causa técnica identificada:** o primeiro coordenador abriu `estado1.log` com `>` (descritor sem `O_APPEND`). Os processos municipais foram criados por `fork()` e sobreviveram ao `SIGKILL` do coordenador, mantendo o descritor de arquivo original e seu offset compartilhado. O coordenador reiniciado abriu o mesmo caminho com `>>` (novo descritor `O_APPEND`). Escritas posteriores dos Municípios pelo descritor antigo podiam sobrescrever mensagens do coordenador reiniciado. Portanto, a contagem de dez mensagens de progresso era uma asserção sobre uma coleta de log sujeita a corrupção, não uma medida confiável do estado persistido.

A Revisão 2.5.2: (a) abre o log desde o início com `O_APPEND`; (b) descarrega buffers antes de `fork()` e após mensagens de inicialização; (c) espera a mensagem de handshake somente depois do offset de linhas anterior ao reinício; e (d) adiciona verificador somente leitura para a evidência WSL real da execução anterior. Esse verificador exige as dez cotas RPC municipais (IDs 10–19), o marcador cumulativo 10/10, a conclusão durável de ambos os Estados, a finalização da Federação, prazo mínimo de 240 s e todos os hashes.

A validação offline da evidência 240 s pode ser usada sem repetir esse ensaio, pois o código funcional de distribuição/recuperação não foi alterado na 2.5.2; a alteração C é somente para flush de saída e a alteração do script corrige a captura. O temporizador real de 300 s, a suíte WSL completa e os analisadores continuam pendentes até execução e resultado registrado no WSL. Não se declara homologação completa nesta auditoria.
