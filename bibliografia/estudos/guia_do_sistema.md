# Guia de estudos do DATASUS distribuído

Este projeto simula a distribuição de consultas e vacinas entre municípios e estados. Cada município atende pedidos fictícios de um arquivo CSV, mantém seu estoque e informa os atendimentos ao estado. Quando um município atende alguém de outra cidade, o sistema registra quem prestou o serviço e de onde veio o usuário. Na reposição do mês seguinte, essa informação determina quem recebe a unidade adicional e de quem ela será descontada. As regras do trabalho estão na [especificação do projeto](especificacao.md).

## Roteiro de leitura

1. [Propósito e regras básicas](#1-propósito-e-regras-básicas)
2. [Arquitetura e mapa de arquivos](#2-arquitetura-e-mapa-de-arquivos)
3. [Identificadores e estruturas de dados](#3-identificadores-e-estruturas-de-dados)
4. [Do CSV ao atendimento definitivo](#4-do-csv-ao-atendimento-definitivo)
5. [Compensação e reposição mensal](#5-compensação-e-reposição-mensal)
6. [Comunicação entre processos](#6-comunicação-entre-processos)
7. [Persistência e retomada](#7-persistência-e-retomada)
8. [Referência de funções](#8-referência-de-funções)
9. [Onde a especificação aparece no código](#9-onde-a-especificação-aparece-no-código)
10. [Como acompanhar a demo](#10-como-acompanhar-a-demo)
11. [Exercícios com respostas](#11-exercícios-com-respostas)

## 1. Propósito e regras básicas

Se o município 3 atende com uma consulta um morador do município 12, o município 3 gasta uma unidade de seu estoque atual. Como o município 3 pertence ao estado 0 e o município 12 pertence ao estado 1, no mês seguinte o estado 0 recebe o crédito dessa consulta e o estado 1 recebe o débito. O estado 0 atribui o crédito ao município 3. O estado 1 atribui o débito ao município 12.

| Conceito | Regra da simulação |
| --- | --- |
| Serviços | `0` identifica consulta e `1` identifica vacina. Cada cálculo trata os serviços separadamente. |
| Estoque municipal | Um município começa com 50 consultas e 50 vacinas quando seu arquivo de dados é criado. A reposição de cada serviço também parte de 50. |
| Cota estadual | O cálculo mensal parte de 500 unidades por serviço, o equivalente a 10 municípios × 50 unidades. O estado coordena a distribuição e informa o estoque do ciclo no log. |
| Abrangência | O código tem capacidade para 32 estados, com 10 municípios por estado. A demo inicia os estados 0 e 1. |
| Mês simulado | A Federação agenda a reposição em intervalos de 5 minutos reais. A janela de retorno de um estado é de 4 minutos a partir do início do ciclo. |
| Saldo negativo | Estoque disponível fica em 0. O valor negativo, em módulo, vira déficit estadual ou obrigação municipal, conforme o nível do cálculo. |

Uma *reserva* é uma unidade do estoque atual comprometida com um pedido ainda pendente. Uma *obrigação* é a parte de um saldo mensal negativo que será descontada de reposições futuras. São controles diferentes. A reserva acompanha um atendimento. A obrigação acompanha o município e o tipo de serviço.

## 2. Arquitetura e mapa de arquivos

Um processo é uma execução do programa com sua própria memória. A demo executa 1 processo da Federação, 2 processos de estado e 20 processos municipais. Cada estado cria seus 10 filhos com `fork()`. A Federação e o estado têm suas próprias funções `main()`. O município usa `executar_municipio()` como ponto de entrada no processo filho, por isso a compilação gera 2 executáveis.

```mermaid
flowchart LR
    C["CSV de pedidos"] --> M["Município"]
    M <-->|"ONC RPC sobre UDP local"| E["Estado"]
    E <-->|"Quadros em conexão TCP"| F["Federação"]
    M --> BM["Binário do município"]
    E --> BE["Binários do estado"]
    F --> BF["Binários da Federação"]
```

**Federação.** Escuta conexões TCP dos estados, agenda os ciclos, coleta relatórios, valida os totais e calcula a compensação. Sua confirmação de fim de ciclo depende dos estados ativos do ciclo.

**Estado.** Conecta-se à Federação para se cadastrar e abre um serviço RPC local para receber pedidos dos próprios municípios. Mantém o histórico dos atendimentos, apura créditos e débitos e distribui as novas cotas.

**Município.** Lê o CSV correspondente ao seu ID global, controla estoque e reservas, envia pedidos e consulta se foram processados. Também atende chamadas RPC de reposição feitas pelo seu estado.

### Quem é dono de cada informação

| Pergunta | Processo que decide | Informação que os outros recebem |
| --- | --- | --- |
| Há unidade disponível para aceitar o próximo pedido? | Município prestador, que conhece o estoque e as reservas. | O estado recebe os dados do atendimento que o município já reservou. |
| Qual é o resultado definitivo do atendimento? | Estado do prestador, que processa a fila e registra o resultado no histórico. | O município consulta a situação da transmição e baixa o estoque quando a situação é concluída. |
| Quanto cada estado terá na próxima reposição? | Federação, que consolida os relatórios de todos os participantes habilitados. | O estado recebe o estoque, o déficit e os débitos dos municípios de seu território. |
| Qual município recebe cada parte da cota? | Estado, que junta a compensação federal aos saldos entre os próprios municípios. | Cada município recebe os estoques e obrigações calculados para seu próprio ID global. |

### Do lançamento ao laço de eventos

1. A Federação restaura ou cria seu cadastro em disco, carrega as pilhas, abre o socket de escuta e começa a aguardar conexões e o horário da próxima compensação.
2. Cada estado abre seu servidor RPC, registra a porta e cria os filhos. O endereço e a porta TCP que aparecem no cadastro da Federação são da conexão entre níveis. A porta RPC é outra, usada localmente pelos filhos.
3. Cada filho fecha a cópia do servidor RPC herdada do pai, carrega seu binário, registra o programa RPC do município e abre o cliente na porta do estado. O filho sinaliza que está pronto pelo pipe e segue para a leitura do CSV. O pai pode iniciar o próximo município assim que recebe esse sinal.
4. Com os filhos iniciados, o estado pode restaurar uma distribuição pendente, receber pedidos RPC e tentar se cadastrar na Federação. O cadastro usa o socket TCP aberto pelo estado. O município usa seu servidor RPC mesmo quando seu cliente está aguardando uma resposta.

O `fork()` cria um processo filho com uma cópia da memória do pai no momento da criação. Por isso, o filho recebe a configuração e os caminhos calculados pelo estado, porém os dados mantidos daí em diante pertencem a processos independentes. O *pipe* de inicialização transporta apenas a notificação de prontidão. Pedidos, resultados e quotas usam os protocolos da especificação. [Arquitetura prevista](especificacao.md#especificação-do-trabalho).

### Como `poll()` encaminha os eventos

Cada processo principal usa um laço de eventos. `poll()` espera até que um descritor tenha algo para ler, indique erro ou vença um prazo. Um descritor é um número pelo qual o sistema operacional identifica um recurso aberto. Na Federação, o laço observa o socket de escuta, os sockets dos estados e o descritor de sinais. No estado, observa a conexão com a Federação, o servidor RPC e os sinais. No município, observa os sinais, o servidor de reposição e o canal que recebe os resultados da thread responsável pelas chamadas RPC ao estado.

| Processo | Como a posição identifica o evento |
| --- | --- |
| Federação | A posição 0 é o servidor TCP. A conexão do estado `i` ocupa `i + 1`. A posição `LIMITE_ESTADOS + 1` monitora sinais. A posição do evento já indica o estado associado. |
| Estado | A posição 0 é a conexão TCP, a posição 1 é o servidor RPC local e a posição 2 monitora sinais. |
| Município | A posição 0 monitora sinais, a posição 1 recebe reposições por RPC e a posição 2 recebe o resultado de cada chamada ao estado. |

O campo `events` diz ao sistema o que observar. `revents` traz o que aconteceu. O código testa `POLLIN` com `&` porque vários sinalizadores podem aparecer no mesmo resultado. `POLLHUP`, `POLLERR` e `POLLNVAL` indicam, respectivamente, encerramento da conexão, erro e descritor inválido. O `poll()` ignora entradas com descritor `-1`.

### Relógios e prazos

| Prazo na implementação | Ação que ele controla |
| --- | --- |
| 300 segundos, com `time(NULL)` | Intervalo agendado pela Federação entre meses simulados. |
| 240 segundos, com `time(NULL)` | Janela de retorno contada a partir do início do ciclo. O estado pode ter uma etapa individual pendente mesmo após o ciclo geral avançar. |
| 10 segundos entre tentativas no estado | Intervalo usado no laço estadual para tentar novo cadastro quando a conexão TCP fica indisponível. |
| 1000 ms na conexão TCP | Prazo de uma espera do `poll()` em `conectar_com_prazo()` para estabelecer a conexão. |
| 5 segundos de espera e 1000 ms entre tentativas no município | A libtirpc aplica o prazo de cada chamada. O laço municipal usa `CLOCK_MONOTONIC` para agendar novas tentativas. |
| 1 segundo na chamada de reposição | Prazo passado pelo estado a `rpc_chamar()`. Se a chamada falha, a reposição continua pendente para uma tentativa posterior. |

`time(NULL)` fornece uma data que pode ser gravada e comparada quando a Federação voltar a executar. `CLOCK_MONOTONIC` mede intervalos dentro de uma execução a partir de um relógio que avança independentemente de ajustes na hora civil. É usado para as novas tentativas de chamadas municipais e para os prazos de leitura dos quadros TCP. [Calendário e prazo na especificação](especificacao.md#passagem-mensal).

No Linux, `abrir_sinais_encerramento()` bloqueia a entrega direta de `SIGINT` e `SIGTERM` e cria um `signalfd`. Assim, o laço trata os sinais pelo mesmo mecanismo usado para esperar a rede. Ao encerrar, o estado envia `SIGTERM` aos filhos e usa `waitpid()` para recolhê-los. Em Federação e estado, `SIGPIPE` é ignorado para que uma falha ao escrever numa conexão fechada seja tratada pelo retorno da operação.

### Arquivos de implementação

Em C, o `.c` contém a implementação, enquanto o `.h` declara o que outros arquivos podem usar. Funções marcadas com `static` nesse projeto são internas ao próprio arquivo.

| Arquivo | Responsabilidade |
| --- | --- |
| [`federacao/federacao.c`](../../federacao/federacao.c) | Servidor TCP, cadastro, controle do relógio mensal, consolidação de dívidas e envio de compensações. |
| [`estado/estado.c`](../../estado/estado.c) | Cliente TCP, servidor RPC dos municípios, criação dos filhos, histórico estadual e reposição municipal. |
| [`municipio/municipio.c`](../../municipio/municipio.c) | Leitura do CSV, estoque, fila, histórico, cliente RPC de atendimento e servidor RPC de reposição. |
| [`municipio/municipio.h`](../../municipio/municipio.h) | Declara `executar_municipio()`, chamada pelo estado após o `fork()`. |
| [`comum/variaveis_gerais.c`](../../comum/variaveis_gerais.c) e [`.h`](../../comum/variaveis_gerais.h) | Definem cotas, limites, códigos de serviço e situação. Implementam operações de bits nos IDs, índices de dívida e tratamento de sinais. |
| [`comum/socket.c`](../../comum/socket.c) e [`.h`](../../comum/socket.h) | Expõem as operações usadas para abrir a escuta TCP e conectar o estado à Federação. |
| [`comum/mensagens_binarias.c`](../../comum/mensagens_binarias.c) e [`.h`](../../comum/mensagens_binarias.h) | Definem os tipos de operação e o formato do quadro TCP. Implementam CRC32 e conversão de inteiros em bytes, ferramentas também usadas no RPC. |
| [`comum/rpc.c`](../../comum/rpc.c) e [`.h`](../../comum/rpc.h) | Implementam as chamadas ONC RPC em UDP local, a identificação dos programas, a codificação XDR e a verificação de integridade. |
| [`comum/persistencia_arquivos.c`](../../comum/persistencia_arquivos.c) e [`.h`](../../comum/persistencia_arquivos.h) | Criam diretórios e leem ou gravam arquivos binários de tamanho fixo e coleções de registros. |

### Arquivos de apoio

- [`especificacao.md`](especificacao.md) define as regras, os formatos conceituais e as etapas do trabalho.
- A [seção de execução deste guia](#10-como-acompanhar-a-demo) reúne os comandos da demo. [`demo/Makefile`](../../demo/Makefile) contém os alvos de compilação, execução, logs e limpeza.
- [`usuarios/`](../../usuarios/) contém os CSVs `municipio_0.csv` a `municipio_19.csv`, identificados pelo município que recebe os pedidos.
- `demo/build/`, `demo/data/` e `demo/logs/` são diretórios gerados. Guardam, respectivamente, os executáveis e objetos, o estado persistido da simulação e a saída dos processos.
- Os arquivos [`.gitignore`](../../.gitignore) e [`demo/.gitignore`](../../demo/.gitignore) definem quais produtos de compilação e de execução o Git ignora.
- [`bibliografia/`](..) reúne as referências da disciplina. O material sobre o município está dividido em [`municipio.md`](../municipio/municipio.md), [`estudo.md`](../municipio/estudo.md) e [`comandos_de_execucao.md`](../municipio/comandos_de_execucao.md).

## 3. Identificadores e estruturas de dados

### Identificadores de estado, município e usuário

O código distribui os municípios em blocos de 10. O ID global é `10 * id_estado + índice_local`. O estado 0 usa os IDs 0 a 9 e o estado 1 usa 10 a 19. Os 32 blocos cobrem os IDs municipais de 0 a 319. O município 12 tem índice 2 no vetor do estado 1 e aparece como ID 12 em registros e mensagens. Nessa distribuição, `id_municipio / 10` recupera o estado e o resto indica o índice local. A validação compara esse estado com o codificado no ID do usuário.

O ID do usuário é um `uint64_t` dividido em 3 campos, dos bits mais significativos para os menos significativos.

```text
[ código da pessoa: 46 bits ][ estado de origem: 5 bits ][ município global de origem: 13 bits ]
```

- `&` aplica uma máscara e mantém apenas os bits desejados. `id & 0x1fff` mantém os 13 bits inferiores.
- `>>` desloca bits para a direita. `(id >> 13) & 0x1f` pula o campo municipal e mantém os 5 bits do estado.
- `<<` desloca um campo para a posição em que ele será gravado. `|` combina os campos já colocados em posições diferentes.

Por exemplo, o código de pessoa 123 do estado 1 e município 12 gera `(123 << 18) | (1 << 13) | 12`, ou `32251916` em decimal. Uma linha `32251916,0` no CSV do município 3 pede uma **consulta no município 3** para um usuário **de origem no município 12**. O arquivo indica onde o atendimento será prestado. O ID indica de onde veio o usuário. [Layout do ID e capacidades na especificação](especificacao.md#especificação-do-trabalho).

### ID da transmição, ID da chamada e ID do ciclo

| Identificador | Onde é usado | O que identifica |
| --- | --- | --- |
| ID da transmição | Solicitação, histórico e consulta de situação | Um atendimento único. Seus 32 bits guardam 13 bits do município prestador e 19 bits de uma sequência persistida. A sequência começa em 1. |
| ID da chamada RPC | Cabeçalho RPC, no campo `rm_xid` | Uma troca de pedido e resposta. Muda em novas tentativas do laço municipal, mesmo quando elas tratam do mesmo atendimento. |
| ID do ciclo | Relatórios, compensações, reposições e confirmações mensais | A referência comum para identificar qual reposição está sendo processada ou retomada. |

Exemplo de transmição do município 3 com sequência 7. O código combina `(3 << 19) | 7`, que resulta em `1572871`. Um reenvio desse pedido usa o mesmo `1572871`. O estado consulta o histórico pelo ID e reaproveita a situação registrada, evitando que a repetição gere um segundo crédito ou débito. [Informações da requisição de atendimento](especificacao.md#3-informações-da-requisição-de-atendimento).

### Vetor, pilha, fila, histórico e máscara

| Estrutura | Como aparece no sistema |
| --- | --- |
| Vetor fixo de dívidas | Há 64 posições, 2 serviços para cada um dos 32 estados. O índice é `2 * id_estado + codigo_servico`. No estado, o valor indica quanto determinado estado lhe deve. Na Federação, o vetor guarda o saldo líquido consolidado do estado por serviço. |
| Vetores municipais | Matrizes de 10 × 2 no estado. A linha é o índice local do município e a coluna é o serviço. Guardam saldo intraestadual, créditos, débitos recebidos e obrigações. |
| Pilha de dívidas | Na terminologia da especificação, é uma coleção de tamanho variável. O código usa vetores dinâmicos, acrescenta registros no fim e percorre as entradas para agrupar ou compactar. |
| Fila FIFO | Guarda IDs de transmições pendentes. O primeiro pedido a entrar é o primeiro candidato a sair. A retirada desloca os elementos restantes com `memmove()`. |
| Histórico | Guarda o registro com ID, usuário, serviço, situação e eventual motivo da rejeição. Pedidos concluídos ou rejeitados saem da fila e permanecem no histórico. |
| Máscara de bits | Usa 1 bit por estado participante ou por município, conforme o controle. `1u << i` seleciona a posição `i`, o OR liga a posição e `&` testa ou preserva posições. No estado, máscaras separadas acompanham tentativa de envio e confirmação municipal. |

## 4. Do CSV ao atendimento definitivo

A descrição a seguir acompanha uma linha válida do CSV. O arquivo costuma começar por `user_id,service`. O leitor aceita os serviços `0` e `1`, remove espaços ASCII e ignora linhas vazias, comentários iniciados com `#` e o cabeçalho. A validação do usuário confere se o município de origem faz parte do estado indicado no próprio ID. [Acesso e estruturas do município](especificacao.md#município).

1. **Leitura e disponibilidade.** O município compara o número da linha com `ultima_linha_csv`. Para uma linha nova e válida, calcula `estoque_disponivel - estoque_reservado` para o serviço. Se o resultado for menor ou igual a 0, informa indisponibilidade. Se houver unidade, cria o ID da transmição, inclui o pedido no histórico e no fim da fila e aumenta a reserva.
2. **Persistência antes do envio.** O avanço no CSV, o ID, a fila e a reserva são gravados no binário municipal. O log de usuário com estado e município de origem indica a leitura de uma linha válida. O resultado definitivo do atendimento é obtido depois.
3. **Pedido RPC.** O município envia o ID da transmição, o ID do usuário, o serviço e o ID global do prestador. O estado verifica integridade, formato e município. Para um pedido novo, grava o histórico com situação pendente e inclui o ID na fila. Para um reenvio igual, devolve a situação registrada. Se o mesmo ID chegar com dados diferentes, rejeita o quadro como erro de protocolo.
4. **Processamento no estado.** Fora da compensação, o estado retira os pedidos na ordem da fila. Registra a movimentação contábil correspondente à origem do usuário e persiste o resultado. Durante a compensação, recebe e grava pedidos para processamento posterior. O retorno do pedido inicial confirma o recebimento e permite que o município prossiga.
5. **Consulta da situação.** Depois de enviar os pedidos da fila carregada, o laço municipal consulta a situação a partir do primeiro ID pendente. Se continuar pendente, mantém a reserva e tenta consultar novamente. Uma chamada perdida pode ser repetida com o mesmo ID da transmição.
6. **Baixa.** Com situação concluída, o município diminui o estoque disponível em 1 e libera 1 unidade reservada. Com situação rejeitada, libera apenas a reserva. Em ambos os casos, atualiza o histórico, retira o ID da fila e grava o novo estado.

| Origem em relação ao município prestador | O que o estado registra no processamento |
| --- | --- |
| Mesmo município | O atendimento local fica concluído sem crédito ou débito de compensação. |
| Outro município do mesmo estado | O prestador ganha 1 no saldo intraestadual do serviço. O município de origem perde 1. A soma dos ajustes dentro do estado permanece 0. |
| Município de outro estado | O estoque atual é controlado pelo prestador. No estado, a dívida interestadual e o crédito municipal aumentam em 1, e a dívida é detalhada pelo município de origem para o relatório. |

O código atual lê o CSV durante a inicialização de cada filho, antes de entrar no laço RPC. Linhas até o cursor são puladas na próxima execução, inclusive as inválidas e as que ficaram sem unidade. A reposição mensal atualiza o estoque e mantém as reservas dos pedidos que entraram na fila.

### Acompanhe uma vaga de consulta

Suponha que o município tenha 2 consultas no estoque e leia 2 pedidos válidos. Os 2 entram na fila e deixam a disponibilidade real em 0, mesmo antes de o estado processá-los. O exemplo abaixo mostra o efeito de concluir um pedido e rejeitar o outro.

| Momento no município | Estoque | Reservas | Disponibilidade real | Pedidos na fila |
| --- | --- | --- | --- | --- |
| Antes de ler os pedidos | 2 | 0 | 2 | Nenhum |
| Após reservar o pedido A | 2 | 1 | 1 | A |
| Após reservar o pedido B | 2 | 2 | 0 | A, B |
| Após consultar A e receber `CONCLUÍDA` | 1 | 1 | 0 | B |
| Após consultar B e receber `REJEITADA` | 1 | 0 | 1 | Nenhum |

O estoque representa unidades ainda não consumidas. Ao concluir A, sai 1 do estoque e 1 das reservas. A disponibilidade real permanece a mesma porque a unidade já estava comprometida. Ao rejeitar B, a reserva é liberada e a disponibilidade aumenta. Um erro de comunicação durante a consulta mantém o pedido pendente no município até que ele consiga receber um resultado definitivo. [Regra dos contadores de estoque e reserva](especificacao.md#2-contadores-de-estoque-e-reservas).

### O que acontece se a resposta inicial se perder

```mermaid
sequenceDiagram
    participant M as Município
    participant E as Estado
    M->>M: Grava ID, fila e reserva
    M->>E: Envia o pedido com ID da transmição
    E->>E: Grava histórico e fila com situação pendente
    E--xM: Resposta inicial se perde
    M->>E: Reenvia o mesmo ID em outra chamada RPC
    E-->>M: Retorna a situação que já está no histórico
    M->>E: Consulta a situação da transmição
    E-->>M: Entrega o resultado registrado
    M->>M: Ao receber resultado definitivo, atualiza a fila e os contadores
```

Se o estado já tiver processado o pedido quando chega o reenvio, sua resposta inicial pode carregar a situação definitiva armazenada. O laço municipal ainda faz a consulta de situação para usar o caminho normal de conclusão. O ID da chamada RPC muda na tentativa. O ID da transmição permanece igual e é o que evita contabilizar o atendimento 2 vezes. [Resposta inicial e resultado na especificação](especificacao.md#2-resposta-inicial-da-requisição--estado-para-município-rpc).

## 5. Compensação e reposição mensal

### Da Federação aos estados

1. **Abertura.** A Federação usa `time(NULL)` para decidir quando iniciar o próximo mês simulado. Em uma base nova, agenda o primeiro ciclo para 5 minutos depois. Registra a data de início, cria um ID de ciclo e grava uma máscara dos estados cadastrados naquele momento. Um estado com etapa pendente conserva seu ID individual.
2. **Coleta.** A Federação envia `MSG_SOLICITACAO_RELATORIO`. O estado salva um corte do ciclo com seus acumuladores para poder repetir o relatório. Envia 64 entradas de dívidas interestaduais, o total de obrigações pendentes por serviço e a pilha de dívidas municipais. Estados sem movimento também respondem, usando dívidas zeradas e nenhuma entrada municipal. Obrigações anteriores, se existirem, continuam no relatório.
3. **Validação.** A Federação verifica ciclo, remetente e tamanho. Depois, para cada par credor e devedor e para cada serviço, compara a soma das dívidas municipais com a posição correspondente do vetor interestadual. Um relatório aceito se torna uma série de registros bilaterais e registros municipais persistidos. Um reenvio pode ser reconhecido pelo ciclo e pelos identificadores dos registros.
4. **Prazo.** A Federação tem uma janela de 4 minutos desde o início. Quando a etapa de um participante fica pendente após o prazo, o controle pode marcá-lo inativo naquele processamento e preservar sua etapa e as dívidas. O cálculo dos demais segue conforme os relatórios disponíveis e as regras de elegibilidade dos créditos e débitos. Um retorno pode retomar a etapa pendente com o mesmo ID.
5. **Cálculo e envio.** A Federação calcula separadamente consultas e vacinas de cada estado elegível. Também agrupa por ID global os débitos dos municípios do estado destinatário, somando valores informados por credores diferentes. Grava o conteúdo da compensação para poder reenviá-lo e o envia por TCP.
6. **Confirmação.** O estado registra a compensação e confirma recebimento à Federação. Essa confirmação libera o controle federal daquele participante. A Federação encerra o ciclo geral depois que os participantes ativos confirmam, zera o acumulador daquele cálculo e compacta as pilhas, mantendo as dívidas ainda sem quitação em algum lado.

O cálculo da Federação, por estado e serviço, é o seguinte.

```text
saldo estadual = 500 + créditos - débitos - obrigações municipais anteriores
estoque estadual = máximo(0, saldo estadual)
déficit estadual = máximo(0, -saldo estadual)
```

Os débitos por município detalham os débitos já considerados no saldo estadual. Eles seguem junto com a compensação para que o estado atribua o desconto ao município certo. O déficit é enviado como quantidade positiva quando o saldo estadual é negativo. [Passagem mensal](especificacao.md#passagem-mensal) e [responsabilidades da Federação](especificacao.md#federação).

### Do estado aos municípios

O estado recebe o novo estoque estadual, o déficit e a lista de débitos dos seus municípios. Valida o destino de cada item e o coloca na matriz de débitos usando o índice municipal local. O cálculo de cada município, repetido para consulta e vacina, parte da base fixa de 50.

```text
saldo municipal = 50 + saldo intraestadual + crédito interestadual
                  - débito interestadual - obrigação anterior
estoque municipal = máximo(0, saldo municipal)
nova obrigação municipal = máximo(0, -saldo municipal)
```

O estoque que sobrou no mês anterior fica fora da fórmula. A reposição usa o valor calculado para substituir o contador municipal e conserva as reservas associadas a atendimentos pendentes. Se o saldo for negativo, a nova obrigação fica registrada para o próximo cálculo. As obrigações de todos os municípios voltam no relatório do estado no mês seguinte.

Antes de enviar qualquer reposição, o estado confere esta igualdade para cada serviço.

```text
soma dos estoques municipais - soma das novas obrigações municipais
    = estoque estadual recebido - déficit estadual recebido
```

Essa igualdade funciona porque os ajustes entre municípios do mesmo estado se anulam na soma. Depois da conferência, o estado chama cada município pelo RPC e verifica na resposta o ID global do destino e o ID do ciclo. Uma confirmação indica que o município aplicou e gravou a reposição. O estado marca o bit correspondente e preserva a marca no binário do ciclo. Quando os 10 confirmam, o estado mantém as obrigações novas, limpa os acumuladores usados na compensação e volta a processar a fila de atendimentos. [Cálculo e conferência estadual](especificacao.md#estado) e [controle de confirmações](especificacao.md#10-controle-de-envio-e-confirmação-dos-municípios).

### Etapas que controlam a fila e a distribuição

No estado, `corte_mensal.etapa` identifica o passo alcançado. A etapa interessa tanto à rede quanto ao processamento dos pedidos RPC.

| Etapa no código | Quando é registrada | O que o estado faz nessa etapa |
| --- | --- | --- |
| `CICLO_INATIVO` | Ao criar o arquivo de ciclo. | Processa a fila e pode abrir um corte quando chega a solicitação de relatório. |
| `CICLO_RELATORIO_ENVIADO` | Ao gravar o corte, antes da tentativa de envio do relatório. | Preserva os dados do corte para responder ao mesmo ciclo e acumula novas transmições na fila. |
| `CICLO_COMPENSACAO_RECEBIDA` | Depois de validar a compensação, ao gravar estoques, déficit e débitos recebidos. | Confirma o recebimento, confere os saldos municipais e tenta repor os estoques dos municípios ainda pendentes. |
| `CICLO_CONCLUIDO` | Após confirmar a reposição nos 10 municípios e registrar as novas obrigações. | Retoma a fila e pode abrir outro corte. Se a Federação repetir a compensação desse ciclo, responde com a confirmação correspondente. |

A Federação acompanha as etapas de cada estado separadamente. `relatorio_solicitado` controla o pedido na conexão atual. `relatorio_recebido`, `compensacao_calculada`, `compensacao_enviada` e `confirmacao_recebida` acompanham o progresso que fica em disco. Quando o estado desconecta, as informações da conexão são recriadas ao se cadastrar novamente, e o arquivo de compensação já calculada pode ser usado no próximo envio. [Etapas e persistência da Federação](especificacao.md#federação) e [fila durante a compensação](especificacao.md#8-fila-fifo-de-requisições-rpc-pendentes).

### Exemplo de ciclo completo

Considere somente a consulta do usuário do município 12 atendido no município 3, sem outros movimentos ou obrigações anteriores.

| Nível | Estado 0, que prestou o serviço | Estado 1, de origem do usuário |
| --- | --- | --- |
| Relatório do período | Informa que o estado 1 deve 1 consulta, detalhada no município 12. Mantém localmente o crédito para o município 3. | Informa seu próprio movimento no período. Neste exemplo, seu vetor de valores a receber está zerado. |
| Reposição estadual | `500 + 1 = 501` consultas. | `500 - 1 = 499` consultas. Recebe o detalhamento do débito do município 12. |
| Reposição municipal | Município 3 recebe 51 consultas. Os outros 9 recebem 50, totalizando 501. | Município 12 recebe 49 consultas. Os outros 9 recebem 50, totalizando 499. |

Agora considere um município com débito de 53 consultas, sem crédito ou outros ajustes. Seu saldo é `50 - 53 = -3`. A reposição entrega 0 consultas e grava obrigação de 3. Na conferência, o município contribui com `0 - 3` para o saldo líquido municipal. Se o período seguinte vier sem outros ajustes, o novo cálculo será `50 - 3 = 47`.

### Exemplo com 2 estados credores e 2 serviços

Considere um ciclo com 3 estados. O município 12, do estado 1, é a origem dos usuários que receberam os serviços abaixo. Admita que os 3 estados participam, os relatórios sejam aceitos e as obrigações anteriores sejam 0.

| Prestador | Consultas | Vacinas | Registro gerado |
| --- | --- | --- | --- |
| Município 3, estado 0 | 3 | 1 | O relatório do estado 0 aponta dívida do estado 1, detalhada no município 12. |
| Município 24, estado 2 | 2 | 2 | O relatório do estado 2 aponta outra dívida do estado 1, também detalhada no município 12. |
| Município 14, estado 1 | 1 | 0 | A consulta gera crédito para o município 14 e débito para o 12 no saldo intraestadual. |

1. Nos relatórios dos estados 0 e 2, a dívida do estado 1 aparece nos índices `2 * 1 + 0 = 2` para consultas e `2 * 1 + 1 = 3` para vacinas. A Federação confere cada relatório com seus próprios registros municipais.
2. Ao preparar a mensagem para o estado 1, a Federação soma os 2 registros de saída dos outros estados por ID global. Envia um único registro para o município 12, com 5 consultas e 3 vacinas a descontar.
3. No estado 1, a reposição estadual fica em `500 - 5 = 495` consultas e `500 - 3 = 497` vacinas. A consulta feita no município 14 redistribui cotas dentro do estado e aparece apenas no cálculo municipal.
4. O município 12 recebe `50 - 5 - 1 = 44` consultas e `50 - 3 = 47` vacinas. O município 14 recebe 51 consultas. Os outros 8 mantêm a base de 50 consultas. Na conferência, `44 + 51 + 8 * 50 = 495` e `47 + 9 * 50 = 497`.

O exemplo separa as 2 funções do relatório. O vetor estadual determina o ajuste entre estados. Os registros municipais permitem localizar o desconto no município de origem correto. [Agrupamento por município devedor](especificacao.md#4-pilha-de-registros-de-dívidas-municipais-recebidos) e [saldo intraestadual](especificacao.md#2-vetor-de-dívidas-intraestaduais).

## 6. Comunicação entre processos

### O socket TCP entre estado e Federação

Um socket é um ponto de comunicação controlado pelo sistema operacional. A Federação faz `bind()` para associar endereço e porta ao socket, usa `listen()` para ouvir e `accept()` para obter um descritor por conexão. O estado usa `bind()` no endereço e porta de origem e `connect()` para iniciar o contato. Após o cadastro, os mesmos descritores transportam relatórios, compensações e confirmações nos 2 sentidos.

TCP entrega um fluxo ordenado de bytes. O formato do quadro fornece os limites de cada mensagem. O receptor lê primeiro um cabeçalho fixo para descobrir quantos bytes ainda precisa ler. Uma chamada de escrita ou leitura pode mover só parte do quadro. As rotinas de transferência repetem a operação até completar a quantidade esperada ou atingir uma condição de erro.

O quadro TCP do projeto possui esta disposição.

| Campo | Tamanho | Finalidade |
| --- | --- | --- |
| Assinatura | 4 bytes | Identifica o formato usado pelo projeto, com o valor `0x44535553`, que corresponde a `DSUS` em ASCII. |
| Versão | 1 byte | Identifica o formato do quadro. O leitor atual espera `1`. |
| Tipo | 1 byte | Seleciona a operação, como cadastro ou relatório mensal. |
| Comprimento | 4 bytes | Indica a soma do tamanho do CRC32 e do tamanho do corpo. |
| CRC32 | 4 bytes | Permite conferir a integridade dos bytes do corpo. |
| Corpo | Variável, até 1 MiB | Guarda os campos da operação na ordem definida pelo código. |

Os 4 primeiros campos compõem o cabeçalho de 10 bytes. Os inteiros são enviados em ordem de rede, com o byte mais significativo primeiro. Por exemplo, `0x1234` ocupa os bytes `12 34` em hexadecimal. O receptor valida assinatura, versão, limites e CRC32 antes de entregar o conteúdo à Federação ou ao estado. A estrutura em memória `struct quadro` guarda tipo, tamanho do corpo e ponteiro para o corpo decodificado.

### O RPC entre estado e município

RPC significa chamada de procedimento remoto. Aqui, o processo cliente identifica qual operação quer executar no processo servidor e envia argumentos. O servidor decodifica o pedido, chama a função correspondente e devolve uma resposta. O projeto usa ONC RPC sobre UDP local. A porta do servidor pode ser atribuída automaticamente e é registrada no `rpcbind`.

- Para enviar atendimento e consultar situação, o município já conhece a porta RPC do estado, recebida ao ser criado. Uma thread usa `clnt_call()` da libtirpc sobre UDP e devolve o resultado pelo canal monitorado com `poll()`. A chamada inicial pode terminar enquanto o atendimento continua na fila do estado.
- Para enviar reposição, o estado usa o número de programa derivado do ID do município. Localiza a porta local pelo `rpcbind` e faz uma chamada com prazo. Entre envios, o estado também atende pedidos recebidos em seu servidor RPC.
- O código usa números de programa distintos para estados e municípios. `RPC_PROGRAMA_ESTADO(id)` soma o ID a `0x30000000`. `RPC_PROGRAMA_MUNICIPIO(id)` soma o ID global a `0x20000000`.
- O conteúdo XDR das chamadas de negócio combina tamanho, corpo de até 64 bytes e CRC32. A resposta passa por validação de tamanho, formato e integridade. A libtirpc associa cada resposta à chamada RPC correspondente.

O CRC32 resulta de um cálculo de 32 bits sobre o corpo. O remetente envia o valor calculado e o receptor refaz a conta. Uma diferença acusa dados corrompidos. No código, `^` é o XOR que mistura um byte ao acumulador. A cada passo, o código testa o bit menos significativo antes de deslocar o acumulador e aplica o polinômio se esse bit era 1.

### Operações e campos na implementação

Os tamanhos a seguir são dos corpos definidos pelo projeto. O quadro TCP ou o envelope RPC acrescenta seus próprios campos. A especificação descreve os campos conceituais. Os arquivos do projeto materializam esses campos como sequências de bytes. [Estruturas de comunicação](especificacao.md#estruturas-de-comunicação-entre-os-níveis).

| Operação | Fluxo | Corpo da mensagem |
| --- | --- | --- |
| `MSG_CADASTRO_ESTADO` | Estado → Federação, TCP | ID do estado, porta local, comprimento do endereço e bytes do endereço anunciado. |
| `MSG_CONFIRMACAO_CADASTRO` | Federação → Estado, TCP | 1 byte com o resultado do cadastro. |
| `MSG_SOLICITACAO_RELATORIO` | Federação → Estado, TCP | ID do ciclo em 8 bytes. |
| `MSG_RELATORIO_ESTADUAL` | Estado → Federação, TCP | Parte fixa de 285 bytes com ciclo, remetente, vetor de 64 dívidas, 2 totais de obrigações e quantidade de registros. Cada registro de 19 bytes guarda estado devedor, ID global do município devedor e 2 quantidades. |
| `MSG_COMPENSACAO_FEDERACAO` | Federação → Estado, TCP | Parte fixa de 45 bytes com ciclo, estado destinatário, 2 estoques, 2 déficits e quantidade de registros. Cada registro de 18 bytes guarda ID global do município devedor e 2 quantidades. |
| `MSG_CONFIRMACAO_COMPENSACAO` | Estado → Federação, TCP | 9 bytes com ID do ciclo e indicador de sucesso. |
| `MSG_PEDIDO_MUNICIPAL` | Município → Estado, RPC | 15 bytes com ID da transmição, ID do usuário, serviço e ID global do prestador. |
| `MSG_CONSULTA_TRANSMICAO` | Município → Estado, RPC | 6 bytes com ID da transmição e ID global do município. |
| Resposta ao pedido ou à consulta | Estado → Município, RPC | 7 bytes com ID da transmição, situação e motivo da rejeição. A situação inicial de um pedido novo é pendente. |
| `MSG_REPOSICAO_MUNICIPAL` | Estado → Município, RPC | 42 bytes com ID global do destino, 2 estoques, 2 obrigações e ID do ciclo. |
| Resposta à reposição | Município → Estado, RPC | 11 bytes com ID global do município, indicador de sucesso e ID do ciclo. |

### Um pedido RPC byte a byte

Retomando a consulta do usuário `32251916` atendido pelo município 3, suponha que o município esteja na sequência 7. `enviar_requisicao()` codifica a transmição `1572871` nos 4 primeiros bytes. Na tabela, o deslocamento começa em 0 e indica onde a função escreve dentro do corpo do pedido.

| Deslocamento | Campo | Valor decimal | Bytes em hexadecimal |
| --- | --- | --- | --- |
| 0 a 3 | ID da transmição | 1572871 | `00 18 00 07` |
| 4 a 11 | ID do usuário | 32251916 | `00 00 00 00 01 ec 20 0c` |
| 12 | Serviço | 0 | `00` |
| 13 a 14 | Município prestador | 3 | `00 03` |

O CRC32 calculado sobre esses 15 bytes é `0x234fd979`. `rpc_enviar()` encaminha o corpo, o CRC32 e o procedimento `MSG_PEDIDO_MUNICIPAL` para a thread. A libtirpc codifica a chamada com XDR. `despachar()` confere o CRC32 ao receber. Depois, `atender_rpc_estado()` usa os deslocamentos para ler os mesmos valores e validar se o prestador pertence ao estado. [Código do pedido](../../municipio/municipio.c#L220), [validação RPC](../../comum/rpc.c) e [requisição na especificação](especificacao.md#1-requisição-de-atendimento--município-para-estado-rpc).

### Como localizar um campo no relatório mensal

O relatório do estado começa com ID do ciclo e remetente. Como o vetor possui 64 inteiros de 4 bytes, ele ocupa 256 bytes. O primeiro registro de dívida municipal começa no deslocamento `9 + 256 + 16 + 4 = 285`. Para chegar a um registro, o receptor multiplica seu índice por 19 e soma 285. Na mensagem de compensação, o prefixo é de 45 bytes e o registro tem 18, porque a mensagem já vai para um único estado devedor.

| Campo | Deslocamento no relatório | Deslocamento na compensação |
| --- | --- | --- |
| ID do ciclo | 0 a 7 | 0 a 7 |
| ID do estado | 8, remetente | 8, destinatário |
| Vetor de dívidas interestaduais | 9 a 264 | — |
| Total de obrigações por serviço | 265 a 280 | — |
| Estoque estadual por serviço | — | 9 a 24 |
| Déficit estadual por serviço | — | 25 a 40 |
| Quantidade de registros municipais | 281 a 284 | 41 a 44 |
| Primeiro registro municipal | 285, se houver registros | 45, se houver registros |

Em ambos os casos, o receptor calcula o tamanho esperado a partir da quantidade de registros declarados e compara com o tamanho realmente recebido. Essa etapa complementa o CRC32. A verificação de integridade trata os bytes do corpo. As rotinas de negócio verificam o significado desses bytes, incluindo ciclo, remetente, destino, tamanho e coerência entre as dívidas informadas. [Relatório](especificacao.md#5-relatório-mensal--estado-para-federação-socket) e [compensação](especificacao.md#6-compensação-mensal--federação-para-estado-socket) na especificação.

## 7. Persistência e retomada

Persistir significa manter informações em disco de modo que uma nova execução possa recuperá-las. Na demo, o caminho de dados é relativo ao diretório `demo/`. Os nomes com `<ID>` variam conforme o estado ou município.

| Arquivo em `demo/data/` | O que contém e para que serve |
| --- | --- |
| `federacao/federacao.bin` | Cadastro, participantes, etapas por estado, obrigações dos relatórios e datas dos ciclos. É carregado ao iniciar a Federação. |
| `federacao/pilha_dividas_estaduais.bin` | Registros bilaterais por credor, devedor e serviço, com a situação do crédito e do débito. |
| `federacao/pilha_dividas_municipais.bin` | Débitos detalhados pelo município global devedor, com o estado credor e as quantidades por serviço. |
| `federacao/compensacao_estado_<ID>.bin` | Corpo da compensação calculada para o estado, pronto para envio ou reenvio. |
| `estado_<ID>/dados_estado.bin` | Vetor interestadual, acumuladores municipais, pilha de débitos a informar, histórico e fila FIFO. |
| `estado_<ID>/ciclo_compensacao.bin` | Corte da compensação, ID e etapa, valores recebidos, obrigações calculadas e máscaras de envio e confirmação. |
| `municipios/municipio_<ID>.bin` | Estoques, reservas, obrigações, sequência de transmições, último ciclo aplicado, cursor do CSV, histórico e fila. |

Arquivos com coleções começam por um cabeçalho com dados fixos e contagens. Em seguida vêm os registros na ordem em que foram passados à biblioteca, por exemplo histórico e fila no município. O leitor confere se o total de bytes corresponde aos tamanhos e contagens esperados. Os binários locais usam a representação em memória das estruturas C. Já os bytes enviados por TCP e RPC seguem formatos explícitos. Alguns cabeçalhos binários têm uma versão validada, como os da Federação, do estado e das pilhas. O cabeçalho municipal atual é lido sem campo de versão.

Para salvar, a biblioteca escreve em um arquivo temporário ao lado do destino, chama `fsync()`, fecha e usa `rename()` para substituir o arquivo. Isso permite publicar cada arquivo completo. O controle entre arquivos separados acontece pela ordem das gravações e pelas etapas da aplicação.

### Situações de retomada

| O que aconteceu | Como o código dá continuidade |
| --- | --- |
| Município encerrou depois de registrar uma linha. | Recarrega cursor, ID, fila e reservas. Linhas até o cursor são puladas. IDs pendentes voltam ao fluxo de envio e consulta. |
| Pedido chegou ao estado, mas o município deixou de receber a resposta. | O município repete o ID da transmição. O estado encontra o histórico e responde com a situação registrada. |
| Estado ficou indisponível durante o ciclo. | A Federação preserva o ID e a etapa do participante e os registros ainda pendentes. O estado pode se cadastrar novamente e receber a solicitação ou a compensação correspondente. |
| Estado reiniciou durante a distribuição interna. | Recarrega o corte e retoma os municípios que ainda não confirmaram. Os municípios com confirmação persistida são pulados. |
| Município gravou a cota, mas a confirmação se perdeu. | Uma reposição repetida com o mesmo ciclo recebe confirmação. O estoque foi aplicado apenas quando o ciclo era mais novo que `ultimo_ciclo_aplicado`. |

### O que é gravado antes de cada resposta

| Ação | Registro em disco que permite retomar | Mensagem ou passo posterior |
| --- | --- | --- |
| Município reserva um atendimento. | No binário municipal, grava a sequência, o pedido no histórico, a reserva, a fila e o avanço do CSV. | Envia o pedido ao estado. |
| Estado recebe um pedido novo. | No binário estadual, grava o registro pendente e o ID na fila. | Responde ao RPC com a situação pendente. |
| Estado processa a fila. | Grava o saldo alterado, a situação final e a remoção da fila. | Uma consulta de situação pode devolver o resultado definitivo. |
| Federação prepara a compensação. | Persiste as marcas nas pilhas e o corpo da mensagem calculada para aquele estado. | Envia o conteúdo gravado e aguarda confirmação. |
| Estado recebe a compensação. | Grava o corte com a etapa `CICLO_COMPENSACAO_RECEBIDA` e os dados validados. | Confirma o recebimento e inicia a distribuição municipal. |
| Município recebe a reposição. | Grava o novo estoque, as obrigações e o ID do ciclo aplicado. | Responde ao estado com o ID do ciclo e a confirmação. |

A confirmação enviada pelo estado à Federação e a confirmação enviada pelo município ao estado fecham etapas diferentes. Um reinício pode ocorrer depois de a Federação ter recebido a confirmação estadual e enquanto alguns municípios ainda aguardam reposição. A máscara salva no estado orienta quais reposições precisam de nova tentativa. `ultimo_ciclo_aplicado` permite que o município responda a uma repetição sem repor o estoque pela segunda vez. [Confirmações](especificacao.md#8-confirmações) e [arquivo municipal](especificacao.md#6-arquivo-de-persistência-do-município).

Em C, `errno` dá contexto quando uma função indica falha. Neste projeto, `EINTR` indica interrupção que pode justificar repetir uma operação. `EAGAIN` e `EWOULDBLOCK` podem indicar que os dados ainda não chegaram. `ETIMEDOUT` identifica expiração de prazo, `EPROTO` aparece em mensagens incompatíveis e `EBADMSG` em um quadro com CRC divergente. Em leitura de binário, `ENOENT` permite distinguir a primeira execução, com arquivo ausente, de uma falha ao ler dados existentes. Quando precisa chamar `close()` ou liberar recursos antes de devolver o erro, o código às vezes salva `errno` para preservar a causa original.

## 8. Referência de funções

Cada tabela descreve as funções definidas naquele arquivo. Funções de bibliotecas, como `poll()`, `fork()`, `read()` e `write()`, aparecem onde ajudam a explicar o fluxo.

### `municipio/municipio.c`

O arquivo combina o papel de cliente de atendimento e o de servidor de reposição. O `struct cabecalho_arquivo` contém os campos persistentes de tamanho fixo. O `struct dados_municipio` acrescenta os vetores alocados em memória e suas capacidades. [Código do município](../../municipio/municipio.c).

| Função | O que faz |
| --- | --- |
| `executar_municipio()` | É a entrada usada pelo filho criado pelo estado. Abre o descritor de sinais, carrega o binário, mostra o estoque inicial, registra o RPC municipal e abre o cliente voltado ao estado. Avisa o pai por um pipe, lê o CSV, roda o laço de eventos e fecha os recursos ao sair. |
| `reservar_historico()` | Garante espaço para o próximo registro no vetor de histórico. Quando precisa crescer, parte de 16 posições ou dobra a capacidade. Faz a alocação com `realloc()` e atualiza o ponteiro e a capacidade após sucesso. |
| `reservar_fila()` | Garante espaço para mais um ID de transmição pendente. Adota a mesma estratégia de crescimento do histórico, em um vetor de `uint32_t`. |
| `salvar_dados()` | Atualiza no cabeçalho as contagens do histórico e da fila e grava os 2 vetores na sequência, junto com estoques, reservas, ciclo e cursor. |
| `aparar_espacos()` | Retorna o início do texto depois dos espaços ASCII iniciais e termina a string após o último caractere relevante. Altera o próprio buffer recebido. |
| `interpretar_servico()` | Converte texto `0` para `CONSULTA` e `1` para `VACINA`, depois de aparar espaços. Retorna erro para outros valores. |
| `validar_id_usuario()` | Extrai estado e município do ID. Confere se o município está na faixa configurada e no bloco de municípios daquele estado. |
| `validar_dados_municipais()` | Confere estoques e reservas, sequência, IDs esperados e serviços. Percorre o histórico e reconstrói as contagens de pendentes para verificar se a fila e as reservas gravadas correspondem a esses registros. |
| `carregar_dados()` | Inicializa as estruturas e lê cabeçalho, histórico e fila. Se o binário estiver ausente, cria uma base com 50 unidades por serviço. Se existir, recompõe os ponteiros em memória e valida a consistência do conteúdo. |
| `liberar_dados()` | Libera os vetores de histórico e de fila alocados pelo município. |
| `localizar_transmicao()` | Isola os 19 bits de sequência do ID e obtém a posição `sequencia - 1` no histórico. Confere também o ID inteiro, o que vincula o registro ao município correto. |
| `enviar_requisicao()` | Monta os 15 bytes de um pedido com ID da transmição, usuário, serviço e município prestador. Envia a operação `MSG_PEDIDO_MUNICIPAL` pelo cliente RPC. |
| `aplicar_estoques()` | Decodifica a reposição e valida destino, ciclo e limites dos estoques. Para um ciclo novo, substitui os estoques, registra obrigações e grava o binário, com restauração do cabeçalho em memória se a gravação falhar. Monta a confirmação também para um reenvio do ciclo já aplicado. |
| `atender_rpc_municipio()` | Aceita o procedimento de reposição, prepara a visão dos dados usada por `aplicar_estoques()` e indica o tamanho esperado da resposta. |
| `consultar_transmicao()` | Envia `MSG_CONSULTA_TRANSMICAO` com o ID do pedido e o ID global municipal. A resposta é recebida pelo laço de eventos. |
| `concluir_transmicao()` | Confere que o pedido está pendente no início da fila e que há reserva para o serviço. Desconta a unidade do estoque quando a situação é concluída, libera a reserva nos 2 resultados definitivos e persiste histórico e fila atualizados. |
| `interpretar_linha_csv()` | Separa as 2 colunas em memória, pula cabeçalho, linhas vazias e comentários, converte o ID decimal e valida serviço e origem. Imprime erros de formato com o número da linha. Retorna 1 para um pedido válido e 0 para uma linha descartada. |
| `reservar_atendimento()` | Verifica se a sequência cabe nos 19 bits e se há espaço nas coleções. Cria o ID, grava o registro pendente em memória, enfileira o ID e incrementa a reserva do serviço. |
| `processar_linha_csv()` | Pula linhas até o cursor persistido, verifica disponibilidade real e solicita uma reserva quando cabe. Grava o avanço e as alterações antes de registrar no log a origem de uma linha válida. |
| `consumir_csv()` | Abre o CSV, lê as linhas com `getline()`, mantém a numeração e chama `processar_linha_csv()`. Trata arquivo inexistente como ausência de pedidos e distingue erro de leitura do fim normal. |
| `tempo_ms()` | Converte o relógio monotônico em milissegundos. O laço deve medir prazos decorridos mesmo se a hora do sistema for ajustada. |
| `processar_eventos()` | Enquanto o pai existe, envia os pedidos da fila e depois consulta a situação do primeiro pendente. Agenda novas tentativas, verifica o ID da transmição nas respostas e atende reposições ou encerramento pelo `poll()`. |

### `estado/estado.c`

`dados_estado` guarda os acumuladores correntes, o histórico e a fila. `corte_mensal` guarda as informações do processamento mensal em andamento. As etapas são inativo, relatório preparado para envio, compensação recebida e concluído. O código passa pelo corte para reproduzir o relatório e continuar a distribuição depois de reiniciar. [Código do estado](../../estado/estado.c).

| Função | O que faz |
| --- | --- |
| `main()` | Lê ID, endereço da Federação e opções locais. Carrega dados e corte, registra o servidor RPC, inicia filhos e tenta retomar o trabalho pendente. Mantém o laço de rede e sinais, tenta reconectar à Federação quando necessário e recolhe os filhos ao sair. |
| `comparar_transmicoes()` | Compara 2 registros pelo ID, retornando valor negativo, 0 ou positivo para `qsort()`. Usa comparações para evitar subtrair IDs grandes. |
| `converter_uint()` | Converte uma opção textual em inteiro decimal com `strtoul()`, confere erro, consumo do texto e limite máximo. |
| `uso()` | Exibe as opções disponíveis e devolve o código de saída fornecido. |
| `salvar_dados_completos()` | Preenche o cabeçalho fixo com vetor de dívidas, compensações e contagens. Grava junto a pilha municipal, o histórico e a fila. |
| `carregar_dados_completos()` | Lê as coleções e reconstrói os vetores em memória. Ordena o histórico por ID para as buscas binárias. Distingue arquivo carregado, ausente e inválido. |
| `restaurar_dados_completos()` | Libera as coleções atuais, limpa contagens e acumuladores em memória e relê a última cópia gravada. É usada em falhas de preparação ou persistência. |
| `carregar_dados_estado()` | Cria o subdiretório `estado_<ID>`, monta o caminho de `dados_estado.bin` e lê os dados ou grava a estrutura inicial vazia. |
| `registrar_na_federacao()` | Abre a conexão TCP com endereço e porta de origem, ajusta os prazos, envia ID, porta e endereço anunciado e verifica a confirmação de cadastro. Fecha a conexão quando essa troca falha. |
| `iniciar_municipios()` | Para cada índice local, calcula o ID global, monta os caminhos CSV e binário e cria um filho com `fork()`. Um pipe informa ao pai se o filho conseguiu iniciar a comunicação RPC. |
| `validar_origem()` | Extrai estado e município de origem de um ID de usuário, escreve os 2 resultados e verifica a relação entre eles. |
| `indice_municipio_local()` | Verifica se o ID global está dentro do bloco do estado e devolve a posição local para indexar suas matrizes. |
| `adicionar_divida_municipal()` | Procura o município de origem na pilha. Incrementa a quantidade do serviço se já houver registro ou acrescenta um novo, com verificações de tamanho e quantidade. |
| `indice_transmicao_estado()` | Faz busca binária no histórico. Retorna a primeira posição com ID maior ou igual ao buscado, que também serve como posição de inserção. |
| `localizar_transmicao_estado()` | Confirma se a posição retornada pela busca contém exatamente o ID solicitado. Devolve o endereço do registro encontrado ou `NULL`. |
| `enfileirar_transmicao()` | Aumenta o vetor da fila e acrescenta o ID no fim, preservando a ordem de chegada. |
| `registrar_atendimento()` | Valida prestador, origem e serviço e aplica a regra contábil. Para atendimento intraestadual, altera os saldos dos 2 municípios. Para atendimento interestadual, registra a dívida do estado de origem, detalha o município de origem e credita o município prestador. |
| `processar_fila_transmicoes()` | Processa o próximo ID pendente em ordem FIFO enquanto a compensação permite. Registra a situação definitiva, retira o ID da fila e grava os dados. Em falha de gravação, tenta recuperar a cópia anterior. |
| `finalizar_ciclo_estado()` | Compara a máscara recebida com a máscara esperada dos 10 municípios. Quando todos confirmam, leva as novas obrigações para os dados correntes, limpa os acumuladores de compensação, grava a etapa concluída e libera a fila. |
| `atender_municipio()` | Trata pedido e consulta. Confere se os bits superiores do ID da transmição correspondem ao município. Uma consulta lê o histórico. Um pedido novo entra no histórico ordenado e na fila, é gravado e recebe a situação pendente. Reenvios válidos recebem a situação existente. |
| `atender_rpc_estado()` | Adapta a chamada que chega do RPC à rotina de atendimento. Confere procedimento e tamanho, extrai o município global do corpo, verifica se é do estado e indica a resposta de 7 bytes. |
| `calcular_saldo_municipal()` | Aplica a fórmula da cota de 50 ao município e serviço. Verifica estouro ao combinar os saldos e devolve estoque e obrigação como valores separados. |
| `subtrair_saldo()` | Faz uma subtração em `int64_t` após conferir se o resultado cabe no tipo. É usada para calcular os saldos líquidos da conferência. |
| `carregar_ciclo()` | Carrega `ciclo_compensacao.bin`, valida versão e etapa e configura o caminho. Se o arquivo estiver ausente, inicializa um corte inativo e grava o binário. |
| `criar_relatorio_estado()` | Calcula o tamanho, aloca e codifica o relatório. Inclui o vetor interestadual do corte, a soma das obrigações municipais por serviço e os registros da pilha de dívidas municipais. |
| `distribuir_cotas()` | Calcula e verifica o saldo agregado, grava as obrigações e monta a reposição RPC de cada município ainda pendente. Persiste tentativa e confirmação, atende chamadas municipais entre reposições e tenta finalizar o ciclo. |
| `atender_federacao()` | Em uma solicitação de relatório, cria ou reutiliza o corte, monta e envia o relatório. Ao receber compensação, valida ciclo, destino e débitos, grava os dados e confirma à Federação antes de chamar a distribuição municipal. |
| `encerrar_municipios()` | Envia `SIGTERM` aos filhos registrados e chama `waitpid()` para que o pai recolha cada processo encerrado. |

### `federacao/federacao.c`

`dados_federacao` contém o controle serializável, incluindo o estado do ciclo e os registros por participante. O vetor de `estado_conectado` contém os descritores ativos e indicadores da conexão atual. As pilhas guardam registros detalhados além do saldo consolidado. [Código da Federação](../../federacao/federacao.c).

| Função | O que faz |
| --- | --- |
| `main()` | Lê opções, carrega dados e pilhas e abre a escuta TCP. No laço `poll()`, aceita estados, processa mensagens de conexões existentes, observa sinais e executa o ciclo quando devido. Ao sair, fecha os descritores e libera as pilhas. |
| `converter_uint()` | Valida e converte uma opção numérica, como a porta, para inteiro decimal dentro do limite solicitado. |
| `uso()` | Mostra as opções da Federação e devolve o código de saída recebido. |
| `carregar_dados()` | Lê `federacao.bin` com tamanho exato. Valida versão e indicador de ciclo ativo. Se o arquivo não existir, grava o cadastro vazio e agenda o primeiro ciclo. |
| `caminho_pilha()` | Junta o diretório de dados ao nome da pilha e verifica se o caminho coube no destino. |
| `caminho_compensacao()` | Monta o caminho do arquivo de compensação de determinado estado. |
| `configurar_prazo_socket()` | Configura os prazos de leitura e escrita no socket. É usada durante identificação e recepção de mensagens do estado. |
| `desconectar_estado()` | Fecha o descritor TCP do estado, se houver, e reseta os controles da conexão em memória. O cadastro e a etapa persistente continuam disponíveis. |
| `adicionar_divida_estadual()` | Acrescenta à pilha um registro de dívida entre 2 estados, depois de verificar espaço e redimensionar o vetor. |
| `adicionar_divida_municipal()` | Acrescenta à pilha um registro detalhado por município de origem, redimensionando a coleção. |
| `salvar_pilhas()` | Grava em 2 binários as pilhas estadual e municipal, com quantidade e tamanho dos registros de cada arquivo. |
| `carregar_pilhas()` | Lê os 2 arquivos das pilhas e devolve os vetores alocados e suas contagens. A ausência de um arquivo corresponde à coleção vazia. |
| `reiniciar_ciclo()` | Define a máscara de participantes, avança o identificador e o agendamento e limpa o saldo temporário. Prepara novos controles para quem já concluiu e preserva as etapas individuais pendentes. |
| `solicitar_relatorio()` | Codifica o ID do ciclo em 8 bytes e envia ao estado a solicitação de relatório usando a conexão existente. |
| `validar_relatorio()` | Confere se os municípios devedores pertencem aos estados declarados e se aparecem uma vez por relatório. Soma cada serviço por estado devedor, verifica limites e compara com o vetor do credor, incluindo a posição zerada do próprio remetente. |
| `receber_relatorio()` | Verifica tipo, origem, ciclo e tamanho, decodifica e valida os campos. Insere os registros sem duplicar os já conhecidos, grava as pilhas e registra as obrigações e a etapa do estado. |
| `relatorios_completos()` | Devolve verdadeiro quando nenhum participante ativo ainda está devendo seu relatório no ciclo corrente. |
| `somar_quantidade()` | Acrescenta uma quantidade sem sinal a um acumulador `int64_t` depois de verificar se o valor e a soma cabem no tipo. |
| `agrupar_dividas_municipais()` | Seleciona os débitos aplicáveis ao estado devedor e soma por município global e serviço. Reúne os registros recebidos de credores diferentes. |
| `criar_compensacao()` | Soma créditos e débitos elegíveis, abate obrigações anteriores e calcula estoque e déficit a partir de 500. Agrupa débitos municipais, codifica a mensagem, associa os registros ao ciclo e salva o conteúdo para reenvio. |
| `carregar_compensacao()` | Lê o corpo da compensação que foi gravado em disco e confere se está dentro do limite de tamanho do quadro. |
| `marcar_compensacao_recebida()` | Percorre as pilhas e marca créditos ou débitos pertencentes ao estado e ao ciclo confirmados. Grava as marcações para que os lados já concluídos sejam reconhecidos na retomada. |
| `enviar_compensacao()` | Carrega o conteúdo já calculado, envia pelo descritor do estado e grava a etapa de envio. Retorna erro quando a conexão ou a transmissão falham. |
| `ciclo_completo()` | Devolve verdadeiro quando todos os participantes ainda ativos confirmaram o recebimento da compensação. |
| `finalizar_ciclo()` | Zera o saldo temporário e marca encerramento no arquivo de controle. Compacta as 2 pilhas, retendo registros cujo crédito ou débito ainda esteja pendente. |
| `receber_registro_estado()` | Aceita uma conexão, lê o cadastro com prazo e valida ID, porta e endereço. Persiste o cadastro, substitui a conexão anterior daquele ID e devolve confirmação. |
| `executar_ciclo()` | Coordena solicitação de relatórios, prazo de retorno, cálculo, envio e conclusão. Quando um estado fica inativo, mantém os dados necessários para retomar sua etapa. |
| `receber_mensagem_estado()` | Lê um quadro já verificado pelo transporte e encaminha relatório ou confirmação. Na confirmação, testa ID do ciclo e indicador de sucesso antes de atualizar as pilhas e a etapa persistente. |

### `comum/variaveis_gerais.c`

O cabeçalho reúne as constantes de negócio e os códigos de situação. O arquivo C implementa a codificação dos identificadores e prepara os sinais que os 3 níveis usam. [Código de variáveis gerais](../../comum/variaveis_gerais.c).

| Função | O que faz |
| --- | --- |
| `estado_usuario()` | Desloca o ID do usuário 13 bits à direita e usa uma máscara de 5 bits para obter o estado de origem. |
| `municipio_usuario()` | Mantém os 13 bits inferiores, que guardam o ID global do município de origem. |
| `criar_id_usuario()` | Limita cada campo aos seus bits, desloca pessoa e estado e usa OR para juntar os 3 campos em um `uint64_t`. |
| `indice_divida()` | Traduz estado e serviço em índice do vetor de 64 posições. Um estado ocupa 2 posições consecutivas. |
| `criar_id_transmicao()` | Combina 13 bits do ID global prestador com 19 bits da sequência para produzir um identificador de atendimento. |
| `abrir_sinais_encerramento()` | Bloqueia `SIGINT` e `SIGTERM` e cria um `signalfd` que o laço pode monitorar. Se a criação falhar, restaura a máscara de sinais anterior e devolve o erro. |

### `comum/socket.c`

Este módulo cuida da abertura dos sockets TCP. Enviar ou receber os campos de uma operação é responsabilidade de `mensagens_binarias.c`. [Código de sockets](../../comum/socket.c).

| Função | O que faz |
| --- | --- |
| `conectar_com_prazo()` | Ativa temporariamente `O_NONBLOCK` e tenta `connect()`. Se a conexão estiver em andamento, espera até 1000 ms no `poll()` e consulta `SO_ERROR` para saber o resultado. Restaura as opções do descritor ao sair. |
| `vincular_origem()` | Resolve o endereço local na família selecionada, ajusta `SO_REUSEADDR` e tenta associar o socket ao endereço e à porta de origem com `bind()`. |
| `abrir_socket()` | Resolve endereços candidatos com `getaddrinfo()` e tenta criar um socket TCP. No servidor, associa e coloca em escuta. No cliente, associa a origem e conecta ao destino. Fecha candidatos que falham. |
| `abrir_servidor_tcp()` | Chama o abridor compartilhado no modo servidor. Devolve o descritor que a Federação usa para aceitar conexões. |
| `conectar_tcp()` | Chama o abridor no modo cliente, com endereço e porta de origem e de destino. Devolve a conexão usada no cadastro estadual. |
| `separar_endereco_e_porta()` | Divide o texto no último `:`, copia o endereço para o buffer e valida a porta no intervalo de 1 a 65535. |

### `comum/mensagens_binarias.c`

O módulo faz a passagem entre inteiros e bytes e entre o fluxo TCP e `struct quadro`. A rotina de CRC32 também é usada pelo RPC. [Código de mensagens binárias](../../comum/mensagens_binarias.c).

| Função | O que faz |
| --- | --- |
| `calcular_crc32()` | Processa os bytes do corpo com XOR e deslocamentos. Aplica o polinômio quando o bit menos significativo é 1 e devolve o valor de verificação de 32 bits. |
| `escrever_tudo()` | Repete `write()` até transmitir todos os bytes ao socket. Retoma em caso de `EINTR` e trata escrita sem avanço como erro. |
| `ler_tudo()` | Usa `poll()` e `recv()` para ler a quantidade solicitada, com prazo calculado pelo chamador. Retorna 1 ao completar, 0 se o fluxo termina antes de qualquer byte da leitura solicitada e -1 em falha ou leitura parcial interrompida pelo fim do fluxo. |
| `ler_u16()` | Combina 2 bytes em ordem de rede em um `uint16_t`. |
| `ler_u32()` | Desloca e combina 4 bytes em ordem de rede em um `uint32_t`. |
| `ler_u64()` | Lê 2 partes de 32 bits em ordem de rede e desloca a parte alta antes de combinar. |
| `escrever_u16()` | Divide um inteiro de 16 bits em 2 bytes, começando pelo byte mais significativo. |
| `escrever_u32()` | Grava um inteiro de 32 bits em 4 bytes, em ordem de rede. |
| `escrever_u64()` | Grava primeiro os 32 bits altos e depois os 32 bits baixos. |
| `enviar_quadro()` | Verifica o tamanho do corpo, aloca o quadro, grava assinatura, versão, tipo, comprimento, CRC32 e corpo e chama `escrever_tudo()`. Libera o buffer temporário após o envio. |
| `receber_quadro()` | Define um prazo a partir da opção do socket, lê cabeçalho e conteúdo, valida formato e CRC32 e devolve um corpo alocado para o chamador. Retorna 1 com quadro válido, 0 com fim limpo antes do cabeçalho e -1 em falha. |
| `liberar_quadro()` | Libera a memória do corpo e zera a estrutura para encerrar seu uso. |

### `comum/rpc.c`

O módulo registra um transporte e uma função de atendimento por processo. O `atendimento_rpc` declarado no cabeçalho é um tipo de ponteiro para a função que recebe procedimento e argumentos e monta a resposta. [Código de RPC](../../comum/rpc.c).

| Função | O que faz |
| --- | --- |
| `xdr_mensagem()` | Codifica ou decodifica o tamanho, os bytes do corpo e o CRC32 com XDR. Confere o limite de 64 bytes antes de processar o corpo. |
| `xdr_vazio()` | Implementa a codificação da resposta sem corpo para a consulta de disponibilidade do ONC RPC. |
| `despachar()` | Trata a consulta de disponibilidade ou decodifica um pedido de negócio. Confere o CRC32, chama o atendimento registrado, calcula o CRC32 da resposta e libera os argumentos. Devolve erro RPC quando a operação falha. |
| `rpc_iniciar()` | Cria um servidor UDP com porta escolhida pelo sistema, registra programa e versão no `rpcbind` e guarda a função de atendimento do processo. |
| `rpc_descritor()` | Devolve o descritor do servidor RPC para inclusão em `poll()`, ou -1 se o servidor estiver ausente. |
| `rpc_porta()` | Devolve a porta RPC do servidor, ou 0 se estiver ausente. O estado passa essa informação aos filhos. |
| `rpc_atender()` | Entrega o próximo evento do descritor à biblioteca RPC, que despacha a chamada. |
| `rpc_fechar_copia()` | Fecha a cópia local do transporte. O filho usa a função para descartar seu descritor herdado sem desregistrar o programa do pai. |
| `rpc_encerrar()` | Confere se o registro pertence à porta do servidor atual, remove o registro correspondente e fecha o transporte. |
| `rpc_chamar()` | Localiza um programa na máquina local, envia uma chamada e aguarda uma resposta com prazo. Confere resultado, tamanho e CRC32 antes de copiar o corpo ao chamador. O estado usa essa função na reposição. |
| `rpc_abrir_cliente()` | Abre um cliente UDP da libtirpc para a porta local do estado e inicia a thread que executa as chamadas. |
| `rpc_enviar()` | Calcula o CRC32 e entrega o pedido à thread pelo canal local. |
| `processar_chamadas()` | Executa cada pedido com `clnt_call()` e devolve a resposta ou o erro pelo canal local. |
| `rpc_receber()` | Lê o resultado pelo canal local, verifica tamanho e CRC32 e copia a resposta. Retorna 1 com resposta válida, 0 para continuar esperando e -1 em erro. |

### `comum/persistencia_arquivos.c`

As funções deste arquivo leem ou gravam bytes em disco. O descritor `struct arquivo`, no cabeçalho, vincula uma contagem, o tamanho de cada registro e o vetor de dados. O `struct registros` interno é o cabeçalho usado para arquivos com uma coleção. [Código de persistência](../../comum/persistencia_arquivos.c).

| Função | O que faz |
| --- | --- |
| `escrever_tudo()` | Escreve a quantidade de bytes solicitada no descritor do arquivo. Repete escritas parciais ou interrompidas e trata falta de progresso como falha. |
| `ler_tudo()` | Lê a quantidade de bytes esperada do arquivo. Trata fim antes da quantidade prevista como erro de entrada e saída. |
| `criar_diretorio()` | Percorre os componentes do caminho e chama `mkdir()` para cada prefixo. Aceita prefixos já existentes. |
| `ler_arquivo_aberto()` | Consulta o tamanho com `fstat()`, aloca espaço e lê todo o conteúdo do descritor recebido. |
| `carregar_arquivo()` | Abre o caminho, lê o arquivo, fecha o descritor e devolve o buffer e o tamanho. Retorna 1 para leitura, 0 para arquivo ausente e -1 para falha. |
| `carregar_arquivo_exato()` | Carrega o arquivo e exige o tamanho esperado antes de copiar os bytes para a estrutura de destino. |
| `salvar_arquivo()` | Cria um temporário, grava todos os bytes, sincroniza, fecha e substitui o destino com `rename()`. Se falhar antes de publicar o arquivo, remove o temporário. |
| `calcular_tamanho()` | Soma o tamanho do cabeçalho e os bytes de cada coleção, conferindo multiplicações e somas contra o limite de `size_t`. |
| `salvar_colecoes()` | Copia o cabeçalho e os registros de cada coleção para um buffer contínuo e o grava com `salvar_arquivo()`. |
| `decodificar_colecoes()` | Lê os campos fixos, verifica versão quando solicitada, recalcula o tamanho a partir das contagens e separa os registros em vetores alocados. |
| `carregar_colecoes()` | Carrega o arquivo e chama o decodificador. Em falha, libera os buffers das coleções já alocadas antes de devolver o erro. |
| `salvar_registros()` | Usa `salvar_colecoes()` para uma coleção, com cabeçalho de versão, tamanho do registro e contagem. É a forma usada nas pilhas da Federação. |
| `carregar_registros()` | Lê uma coleção e valida o tamanho de cada registro contra o tamanho esperado pelo chamador. Devolve o vetor e a quantidade de entradas. |

## 9. Onde a especificação aparece no código

| Regra da especificação | Onde acompanhar a implementação |
| --- | --- |
| [Protocolo por nível, CRC32 e ID 46/5/13](especificacao.md#especificação-do-trabalho) | `socket.c` abre o TCP. `mensagens_binarias.c` delimita e verifica quadros. `rpc.c` codifica e valida as chamadas locais. `variaveis_gerais.c` monta e extrai os campos do usuário. |
| [Mês de 5 minutos e retorno em até 4 minutos](especificacao.md#passagem-mensal) | As constantes e as funções `reiniciar_ciclo()` e `executar_ciclo()` da Federação definem o calendário, a etapa e o controle dos participantes. |
| [Vetor estadual de 64 posições e pilhas bilaterais](especificacao.md#estruturas-de-dados-da-federação) | `indice_divida()` define a posição. `receber_relatorio()` preenche as pilhas. `criar_compensacao()` calcula o saldo consolidado e `agrupar_dividas_municipais()` reúne por ID global. |
| [Créditos e débitos municipais e conferência contábil](especificacao.md#estado) | `registrar_atendimento()` aplica a regra pela origem. `calcular_saldo_municipal()` e `distribuir_cotas()` calculam, conferem e enviam a reposição. |
| [Fila FIFO, histórico e máscaras](especificacao.md#estruturas-de-dados-do-estado) | `atender_municipio()` grava a entrada. `processar_fila_transmicoes()` muda a situação. `distribuir_cotas()` e `finalizar_ciclo_estado()` usam as confirmações municipais persistidas. |
| [Reserva, baixa após confirmação e dados do município](especificacao.md#município) | `processar_linha_csv()` e `reservar_atendimento()` controlam a entrada. `processar_eventos()` consulta o estado. `concluir_transmicao()` efetiva a baixa. `aplicar_estoques()` substitui a cota do novo ciclo. |
| [Relatório, compensação e reposição](especificacao.md#estruturas-de-comunicação-entre-os-níveis) | `criar_relatorio_estado()` prepara o relatório, `criar_compensacao()` produz a resposta federal e `distribuir_cotas()` codifica a reposição municipal. |
| [Confirmações em momentos diferentes](especificacao.md#8-confirmações) | `atender_federacao()` confirma a gravação da compensação estadual. `aplicar_estoques()` confirma a reposição municipal. Os 2 controles de fim de ciclo são independentes. |

### Decisões concretas da implementação

- **ID do serviço municipal.** A especificação relaciona o serviço RPC ao ID global. No código, o ID global compõe o número de programa RPC ao ser somado à base municipal. Isso permite distinguir esse programa dos programas estaduais.
- **Portas e ambiente.** A especificação prevê a Federação externa na porta 80 e permite outra porta no teste local. A demo usa 1701 para a Federação e `1800 + id_estado` como porta TCP de origem padrão dos estados. A porta UDP do RPC é atribuída separadamente.
- **Representação das pilhas.** A palavra *pilha* descreve as coleções variáveis de dívidas na especificação. A implementação usa vetores dinâmicos com adição ao fim, varredura para agrupamento e compactação para descartar itens quitados.
- **Formatos de rede.** A especificação define os dados que precisam viajar. Cada lado codifica os campos pelo tamanho e pela ordem esperados no fluxo correspondente. A estrutura usada em memória organiza os dados para as funções do processo.

## 10. Como acompanhar a demo

### Compilar e iniciar

No Debian ou Ubuntu, a instalação das dependências da demo usa os comandos abaixo. `build-essential` fornece compilador e `make`. `pkg-config` ajuda o Makefile a encontrar a biblioteca e os arquivos de cabeçalho de `libtirpc-dev`. O serviço `rpcbind` precisa estar ativo durante a execução para registrar e localizar os serviços RPC.

```sh
sudo apt update
sudo apt install build-essential pkg-config libtirpc-dev rpcbind
sudo service rpcbind start
```

Na raiz do repositório, compile com `make -C demo`. Os executáveis ficam em `demo/build/federacao` e `demo/build/estado`. O primeiro inclui os módulos de TCP e persistência. O segundo também inclui o município e se liga à `libtirpc`. [Regras de compilação no Makefile](../../demo/Makefile).

Para executar, mantenha a Federação e os 2 estados em terminais separados. Use `make -C demo federacao`, `make -C demo estado-0` e `make -C demo estado-1`. Um quarto terminal pode exibir os 3 arquivos com `make -C demo logs`.

| Opção | Processo | Para que serve |
| --- | --- | --- |
| `--bind ENDERECO` | Federação e estado | Endereço local em que o socket é associado. No estado, vale para a conexão TCP de origem. |
| `--port PORTA` | Federação e estado | Porta de escuta na Federação ou porta TCP de origem no estado. |
| `--id ID` e `--federacao HOST:PORTA` | Estado | Identidade do estado e destino TCP para o cadastro. |
| `--anunciar ENDERECO` | Estado | Endereço que o estado informa à Federação durante o cadastro. |
| `--data-dir DIRETORIO` | Federação e estado | Base dos arquivos persistentes. A demo passa `data/federacao` para a Federação e `data` para os estados a partir de `demo/`. |
| `--csv-dir DIRETORIO` | Estado | Pasta que os municípios usarão para procurar arquivos `municipio_<ID>.csv`. |

Use `Ctrl+C` para encerrar os processos nos terminais. Com todos parados, `make -C demo clean` remove os executáveis e objetos da demo. `make -C demo reset` apaga os dados e logs da demo, incluindo o histórico dos atendimentos e o andamento da compensação. Uma nova execução depois de `reset` cria estoques e identificadores a partir da base inicial.

### Ler os logs

| O que aparece no log | Etapa correspondente |
| --- | --- |
| Federação ouvindo e estados conectados | A escuta TCP está ativa e os estados concluíram o cadastro. |
| Estoque inicial nos municípios | Cada filho criou um binário com 50 unidades por serviço ou carregou os valores já persistidos. |
| Linha com usuário, estado e município de origem | O CSV foi lido e a origem foi extraída do ID. A linha pode ter gerado um pedido pendente ou indisponibilidade. |
| Estoque do ciclo no estado | O estado recebeu os valores da Federação e gravou a etapa da compensação. |
| Estoques atualizados nos municípios | O município aplicou e gravou a reposição daquele ciclo. |
| Encerramento do ciclo mensal ou da compensação municipal | A Federação recebeu as confirmações dos estados ativos ou o estado recebeu as confirmações dos seus municípios, conforme o processo que escreveu o log. |

Os logs dos municípios são capturados no arquivo do estado que os iniciou. Como os municípios são processos distintos, a ordem das mensagens de inicialização pode variar entre execuções. Dentro de cada município, a ordem de conclusão continua sendo definida pela sua fila. Os horários de reposição vêm do agendamento persistido da Federação, então um reinício pode continuar um ciclo ou esperar apenas o tempo restante até a próxima abertura.

| Situação observada | Onde começar a investigar |
| --- | --- |
| O estado informa falha no registro RPC. | Confira o serviço `rpcbind` e a saída de `rpc_iniciar()` no log do estado. |
| O estado mostra estoques municipais iniciais, mas ainda não aparece na Federação. | Confira endereço e porta usados em `--federacao` e acompanhe a tentativa de cadastro em `registrar_na_federacao()`. |
| Uma linha informa serviço indisponível. | Em `processar_linha_csv()`, verifique o estoque disponível menos as reservas daquele serviço. O cursor persistido avança depois de processar a linha. |
| Há log de origem do usuário sem log de atendimento concluído. | A saída indica consumo da linha. A situação definitiva está no histórico e é lida por `consultar_transmicao()`. A confirmação produz a baixa dentro de `concluir_transmicao()`. |
| O estoque estadual aparece antes dos municipais. | A ordem reflete os 2 níveis de confirmação. O estado registra a compensação antes de enviar as reposições RPC. |
| O processo informa falha ao carregar um `.bin`. | Verifique o caminho usado em `--data-dir`, as permissões, o tamanho e a versão esperados pelo leitor. O estoque é inicializado em arquivo ausente. Um arquivo incompatível segue o caminho de erro. |

### Laboratório com 1 pedido

Este exercício reproduz a consulta interestadual do [exemplo de ciclo completo](#exemplo-de-ciclo-completo) em um diretório novo. Pare instâncias anteriores da demo antes de usar as mesmas portas e programas RPC. Com a demo compilada, execute os comandos seguintes na raiz do repositório.

```sh
laboratorio=$(mktemp -d /tmp/datasus-estudo.XXXXXX)
mkdir -p "$laboratorio/usuarios"
printf '%s\n' 'user_id,service' '32251916,0' > "$laboratorio/usuarios/municipio_3.csv"
printf '%s\n' "$laboratorio"
```

Use o caminho impresso para definir `laboratorio` em cada um dos 3 terminais. O `--data-dir` aponta para o laboratório, de modo que a observação começa com estoques novos e mantém os dados da demo em outro diretório. Rode uma linha por terminal, a partir da raiz.

```sh
demo/build/federacao --bind 127.0.0.1 --port 1701 --data-dir "$laboratorio/data/federacao"
demo/build/estado --id 0 --federacao 127.0.0.1:1701 --data-dir "$laboratorio/data" --csv-dir "$laboratorio/usuarios"
demo/build/estado --id 1 --federacao 127.0.0.1:1701 --data-dir "$laboratorio/data" --csv-dir "$laboratorio/usuarios"
```

1. Ao iniciar, os municípios mostram 50 consultas e 50 vacinas. Somente o município 3 tem um pedido no CSV. Seu log indica usuário `32251916`, estado de origem 1 e município de origem 12.
2. Com os 2 estados conectados, aguarde a primeira reposição, agendada para cerca de 5 minutos após a inicialização da base federal. Os estoques estaduais de consultas esperados são 501 no estado 0 e 499 no estado 1. Os estoques estaduais de vacinas continuam em 500.
3. O município 3 recebe 51 consultas e o município 12 recebe 49. Os outros municípios recebem 50 consultas. Todos recebem 50 vacinas. Compare os logs de cada nível com as funções `criar_compensacao()`, `distribuir_cotas()` e `aplicar_estoques()`.
4. Encerre os processos. Uma nova execução com o mesmo diretório carrega os estoques gravados e pula a linha do CSV que já foi consumida.

### Ordem de leitura do código

Para uma leitura guiada do código, comece por `executar_municipio()`, siga `processar_linha_csv()` e `processar_eventos()`, depois abra `atender_municipio()` e `registrar_atendimento()` no estado. Para seguir o fluxo de reposição, comece por `executar_ciclo()` na Federação e passe por `atender_federacao()`, `distribuir_cotas()` e `aplicar_estoques()`. Por fim, consulte os módulos comuns para ver como cada mensagem foi codificada, validada ou gravada.

## 11. Exercícios com respostas

1. **Que dívida entra no relatório para uma vacina prestada no município 14 a um morador do município 12?** Os 2 municípios pertencem ao estado 1. O estado registra `+1` para o prestador e `-1` para a origem no vetor intraestadual de vacinas. Esses movimentos ficam no cálculo interno. [Compensação intraestadual](especificacao.md#2-vetor-de-dívidas-intraestaduais).
2. **Qual posição do vetor representa vacinas devidas pelo estado 31?** A posição `2 * 31 + 1 = 63`, que é a última do vetor de 64 posições. [Vetor interestadual](especificacao.md#1-vetor-de-dívidas-interestaduais).
3. **Uma consulta de situação devolveu `PENDENTE`. O que muda no estoque?** A unidade segue reservada e o estoque disponível ainda representa uma unidade não consumida. O município consulta novamente até ter um resultado definitivo. [Consulta de situação](especificacao.md#3-consulta-de-situação-da-transmição--município-para-estado-rpc).
4. **Por que o estado usa o déficit estadual na conferência dos estoques municipais?** Se a Federação calcula saldo `-8`, envia estoque 0 e déficit 8. O saldo líquido esperado é `0 - 8 = -8`. A soma dos estoques municipais menos as obrigações precisa chegar a esse valor. [Conferência contábil](especificacao.md#estado).
5. **O município aplicou o ciclo 4 e perdeu a confirmação. O que acontece se receber a mesma reposição?** Ao reconhecer `ultimo_ciclo_aplicado = 4`, devolve a confirmação do ciclo já gravado. A substituição dos estoques ocorre quando recebe um ciclo novo. [Atualização de estoques](especificacao.md#7-atualização-dos-estoques--estado-para-município-rpc).
