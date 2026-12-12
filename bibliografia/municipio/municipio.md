# Município: do básico ao fluxo completo

Este material acompanha a implementação do processo municipal em
[`municipio/municipio.c`](../../municipio/municipio.c) e
[`municipio/municipio.h`](../../municipio/municipio.h). A ideia é começar pela
função do Município no sistema e avançar até transmições, RPC e persistência.

## 1. O que o Município faz?

O Município é o ponto de entrada dos atendimentos. Ele:

1. lê pedidos de consulta e vacinação de um arquivo CSV;
2. verifica se há estoque livre;
3. reserva uma unidade e envia o pedido ao Estado;
4. acompanha o resultado da transmição;
5. só desconta o estoque quando o Estado confirma o atendimento;
6. recebe e aplica os novos estoques enviados pelo Estado a cada ciclo mensal.

O Município não calcula as compensações entre cidades. Ele envia os dados do
atendimento ao Estado, que registra os créditos e débitos e coordena as
reposições.

## 2. Processos e identificadores

Cada Município é um processo independente, iniciado pelo processo do Estado.
Embora a lógica seja a mesma para todos, cada processo possui um ID global,
estoques e arquivo de persistência próprios.

O ID do usuário é um `uint64_t` dividido em três campos:

| Bits | Campo |
|---:|---|
| 46 mais significativos | código da pessoa |
| 5 seguintes | Estado de origem |
| 13 menos significativos | Município global de origem |

O código extrai Estado e Município com deslocamentos e máscaras de bits,
usados em [`comum/variaveis_gerais.c`](../../comum/variaveis_gerais.c).
O Município de origem é global: não deve ser confundido com o índice local de 0 a 9 usado para
organizar os dez processos de um Estado.

Na configuração demonstrativa, o ID global é calculado como
`10 * ID_ESTADO + índice_local`. Assim, o Estado 0 usa os Municípios 0–9 e o
Estado 1 usa 10–19. Os serviços também têm códigos fixos: `0` significa
consulta e `1` significa vacina.

## 3. Entrada de atendimentos por CSV

Cada processo lê `municipio_<ID_GLOBAL>.csv`, com cabeçalho `user_id,service`.
Cada linha válida contém um ID de usuário e o código do serviço:

```csv
user_id,service
262144,0
524288,1
```

O Município ignora o cabeçalho, linhas vazias e linhas comentadas. Para cada
pedido, verifica se:

- o ID do usuário é numérico e sua origem corresponde a um par Estado/Município
  válido;
- o serviço é `0` ou `1`;
- existe estoque disponível, descontando as unidades que já estão reservadas.

O número da última linha lida é persistido. Se o processo reiniciar, ele não
reprocessa as linhas já registradas. Nesta versão de demonstração, o CSV é a
entrada inicial do processo, não um terminal interativo.

## 4. Estoque disponível e reserva

O Município mantém, para cada serviço:

- **estoque disponível**: unidades ainda não consumidas no período;
- **estoque reservado**: unidades comprometidas com pedidos ainda sem resultado
  definitivo;
- **obrigação pendente**: valor informado pelo Estado para ser descontado de
  reposições futuras.

A quantidade que pode ser comprometida é:

```text
disponibilidade real = estoque disponível - estoque reservado
```

Quando há disponibilidade, o Município cria uma transmição e incrementa a
reserva antes de enviar o pedido. Isso evita que dois pedidos usem a mesma
unidade. Enquanto o Estado não responde definitivamente, a unidade continua
reservada, mas ainda não foi consumida.

## 5. Identificador e estados de uma transmição

Cada pedido recebe um ID de transmição de 32 bits:

```text
13 bits mais significativos: ID global do Município
19 bits menos significativos: contador sequencial persistente
```

O contador é salvo antes do envio. Assim, reiniciar o processo não faz com que
ele reutilize IDs anteriores. A composição e extração desses campos são
implementadas em [`comum/variaveis_gerais.c`](../../comum/variaveis_gerais.c).

Uma transmição pode estar em um destes estados:

| Estado | Significado |
|---|---|
| Pendente | pedido enviado ou aguardando processamento pelo Estado |
| Concluída | o Estado confirmou o atendimento |
| Rejeitada | o Estado recusou o pedido |

O histórico mantém todas as transmições, inclusive as concluídas e rejeitadas.
A fila local contém apenas as pendentes e preserva a ordem de chegada.

## 6. Conversa assíncrona com o Estado

O Município chama o Estado por RPC. A chamada de atendimento leva o ID da
transmição, o ID do usuário, o serviço e o ID global do Município prestador.
O CRC32 do conteúdo é verificado pela camada RPC em
[`comum/rpc.c`](../../comum/rpc.c).

O fluxo é:

```text
Município                     Estado
    | -- pedido de atendimento --> |
    | <-- recebido / pendente ---- |
    |                              | registra e processa quando possível
    | -- consulta de situação ---> |
    | <-- pendente ou resultado -- |
```

O Estado pode manter pedidos em sua fila durante a compensação mensal. Por
isso, a chamada inicial não significa que o atendimento foi concluído. O
Município consulta a situação posteriormente. O mesmo laço usa `poll()` para
receber as respostas e atender chamadas de reposição enquanto aguarda.

- **Se concluída:** decrementa uma unidade do estoque disponível e libera a
  reserva.
- **Se rejeitada:** libera somente a reserva; o estoque disponível não muda.
- **Se ainda pendente:** mantém a reserva e volta a consultar mais tarde.

O Estado reconhece um ID de transmição já recebido e não contabiliza o pedido
novamente. Isso permite retransmitir pedidos pendentes após uma reinicialização
sem duplicar créditos ou débitos.

## 7. Reposição mensal enviada pelo Estado

Após calcular as compensações, o Estado envia ao Município os novos estoques de
consulta e vacina, as obrigações pendentes e o identificador do ciclo.

O Município substitui o estoque disponível pelos valores recebidos: o saldo
não utilizado do período anterior não é acumulado. As reservas das transmições
que ainda estão pendentes são mantidas; elas continuam reduzindo a
disponibilidade real.

O ID do último ciclo aplicado fica persistido. Se a mesma atualização for
retransmitida, o Município a reconhece e confirma novamente sem aplicar a
reposição duas vezes. Ao salvar os novos valores, ele confirma ao Estado o
recebimento e a aplicação.

## 8. Persistência e recuperação

Cada processo mantém seu próprio arquivo municipal, localizado no diretório de
dados. O arquivo guarda:

- estoques disponíveis e reservados;
- obrigações pendentes e último ciclo aplicado;
- sequência de transmições e última linha do CSV processada;
- histórico de transmições e fila de pedidos pendentes.

Ao iniciar, o Município carrega esses dados e verifica sua consistência: os IDs
do histórico devem pertencer ao Município, a fila deve corresponder às
transmições pendentes e as reservas devem coincidir com os pedidos pendentes.
Se a validação falhar, o processo reporta erro em vez de continuar com
contadores inconsistentes.

Os arquivos são gravados por meio das rotinas de
[`comum/persistencia_arquivos.c`](../../comum/persistencia_arquivos.c), que substituem o arquivo
de forma atômica. Isso reduz o risco de deixar um estado parcialmente gravado
em caso de interrupção.

## 9. Ciclo de vida do processo

O Município registra seu serviço RPC antes de sinalizar ao Estado que está
pronto. Depois de ler o CSV e acompanhar os pedidos pendentes, ele permanece
ativo, aguardando atualizações de estoque do Estado. Portanto, terminar de
processar o arquivo de entrada não encerra o processo nem impede a participação
nos próximos ciclos.

O processo encerra quando recebe um sinal de término ou quando detecta que o
processo do Estado ao qual pertence foi encerrado.

## 10. Como estudar e demonstrar

Uma ordem útil para acompanhar o código é:

1. `executar_municipio`: inicialização, registro RPC e ciclo de vida;
2. `consumir_csv` e `processar_linha_csv`: entrada e validação dos pedidos;
3. `processar_eventos`, `enviar_requisicao` e `consultar_transmicao` para acompanhar as chamadas RPC;
4. `concluir_transmicao`: consumo ou liberação da reserva;
5. `aplicar_estoques`: reposição e confirmação do ciclo;
6. `carregar_dados`, `salvar_dados` e `validar_dados_municipais`: persistência.

Para uma demonstração local, a Federação, os Estados e os Municípios podem ser
processos separados na mesma máquina. A comunicação RPC depende do `rpcbind` e
das dependências ONC RPC indicadas em
[`demo/execucao_demo.md`](../../demo/execucao_demo.md). Nesta implementação, o cliente RPC usa
`127.0.0.1`; portanto, a conversa RPC é local à máquina.
