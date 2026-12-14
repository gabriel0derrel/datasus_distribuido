# Simulacro do DATASUS

Sistema distribuído em três níveis — Federação, Estado e Município — que simula a distribuição e a compensação mensal de consultas e vacinas entre unidades de saúde.

**SO:** Linux ou WSL  
**Linguagem:** C (tipos padrão POSIX)  
**Protocolo:** RPC entre Município e Estado (pois o *bind* é automático) e Sockets entre Estado e Federação.  
**Verificação de Integridade:** Hash CRC32 enviado no payload de cada requisição para garantir a confiabilidade dos dados. Sempre que se receber uma requisição, deve-se verificar a integridade.

## Sumário 

- [Como executar](#como-executar)
- [Visão geral](#visão-geral)
- [Passagem mensal](#passagem-mensal)
- [Federação](#federação)
- [Estado](#estado)
- [Município](#município)
- [Estrutura de arquivos](#estrutura-de-arquivos)

---

## Como executar

A demo local compila os mesmos fontes do projeto, mas mantém os executáveis, arquivos persistentes e logs dentro de `demo/`. O `Makefile` principal e os fontes do projeto não são modificados. Os CSVs de exemplo são reutilizados de `usuarios/`, sem cópias.

### Requisitos

No Debian/Ubuntu ou WSL:

```sh
sudo apt update
sudo apt install build-essential pkg-config libtirpc-dev rpcbind
sudo service rpcbind start
```

### Compilar

Na raiz do repositório:

```sh
make -C demo
```

### Executar em três terminais

Rode cada comando a partir da raiz do repositório. Cada processo também registra sua saída padrão e seus erros em um arquivo separado dentro de `demo/logs/`. A saída dos Municípios filhos fica junto ao log do Estado que os iniciou.

**Terminal 1 — Federação:**

```sh
make -C demo federacao
```

**Terminal 2 — Estado 0:**

```sh
make -C demo estado-0
```

**Terminal 3 — Estado 1:**

```sh
make -C demo estado-1
```

Para acompanhar todos os logs em outro terminal:

```sh
make -C demo logs
```

Encerre os processos com `Ctrl+C`.

Os logs capturam todas as mensagens que os programas já emitem, incluindo estoques atualizados, serviços indisponíveis, etapas do ciclo e erros. O código atual não registra uma linha para cada solicitação concluída com sucesso; adicionar esse nível de rastreamento exigiria instrumentar o código principal ou manter uma cópia instrumentada separada.

### Recomeçar do zero

Pare os três processos antes de limpar os dados persistentes e logs exclusivos da demo:

```sh
make -C demo reset
```

Isso não remove `data/` nem `logs/` da raiz do projeto. Para apagar apenas os executáveis e objetos da demo:

```sh
make -C demo clean
```

---

## Visão geral

O sistema é subdividido em três níveis: Federação, Estado e Município, sendo cada um representado por um processo no computador durante o teste no computador; na versão final, a Federação é um servidor externo dedicado.

### Identificação do usuário

O ID do usuário é um `uint64_t`, no qual os primeiros 46 bits correspondem ao código único do usuário, os 5 bits seguintes correspondem ao código único do Estado e os 13 bits restantes correspondem ao código único do Município. O código numérico de cada Município é único em toda a Federação, e não apenas dentro de seu respectivo Estado. **[46/5/13]**, nessa exata ordem.

A identificação do Estado e do Município de origem do usuário é realizada por meio desse ID, utilizando operações *bitwise*. Sempre que um Município for identificado nas estruturas de dados, nos registros ou nas mensagens, deverá ser utilizado seu ID global, único em toda a Federação. Não devem ser utilizados identificadores municipais locais que possam se repetir entre Estados.

### Serviços

Os serviços possuem os seguintes códigos numéricos: **0 = consulta** e **1 = vacina**.

### Dimensões e estoques

A Federação pode possuir até 32 Estados e, por padrão, cada Estado possui 10 Municípios.

O sistema consiste em um simulacro do DATASUS. Nesse sistema, cada Estado possui 500 vacinas e 500 consultas disponíveis, enquanto cada Município possui 50 vacinas e 50 consultas disponíveis.

### Regras de compensação

Quando um usuário de outro Estado realiza uma consulta ou vacinação em um Município, o Estado onde o serviço foi realizado recebe da Federação mais uma consulta ou vacina no mês seguinte, enquanto a quantidade correspondente é decrescida do Estado de origem do usuário.

O mesmo princípio se aplica aos Municípios: quando um usuário de outra cidade realiza uma consulta ou vacinação, o Município onde o serviço foi realizado recebe mais uma consulta ou vacina no mês seguinte. Quando a cidade de origem pertence ao mesmo Estado, a quantidade correspondente é decrescida do Município de origem. Quando o Estado de origem é diferente, o Município que realizou o atendimento também recebe uma compensação, e a quantidade correspondente é decrescida do Município de origem.

A cada reposição mensal, cada Município utiliza **50 unidades como base fixa** para o cálculo de seu novo estoque. A quantidade que sobrou no contador do mês anterior é totalmente desconsiderada, não sendo acumulada para o período seguinte. O novo estoque é calculado a partir dessa base e das compensações e obrigações pendentes. A mesma regra de reposição fixa é aplicada a cada novo período: o estoque não utilizado não é transportado para o mês seguinte.

As quantidades que resultarem em saldo negativo não serão descartadas nem convertidas em estoque negativo disponível. Serão registradas como obrigações pendentes, permanecendo armazenadas para serem abatidas nas reposições dos meses posteriores até sua quitação. Essa regra é aplicada tanto às compensações estaduais quanto às municipais.

---

## Passagem mensal

A passagem mensal é ditada pela Federação, e a passagem dos meses ocorre a cada 5 minutos do tempo real, a partir da biblioteca `time.h`.

A Federação concede até 4 minutos, contados a partir do início do processamento mensal, para que um Estado indisponível retorne e retome sua participação. Caso o Estado não retorne dentro desse prazo, será considerado inativo durante o ciclo corrente. Os dados e a etapa de processamento já alcançada permanecem persistidos. Quando o Estado retornar, o processamento será retomado a partir da última etapa registrada, sem repetir as operações já concluídas.

---

## Federação

**Porta:** 80 (aplicação final, com servidor externo dedicado à Federação); 1701 ou outra (para testes no computador).

Comunica-se apenas com os Estados.

Possui a função de realizar a distribuição e a compensação interestadual de consultas e vacinas, além de coordenar o encaminhamento dos débitos municipais entre os Estados.

No início da aplicação, recebe uma conexão de todos os Estados cadastrados para a execução e os armazena em um vetor de Estados ativos. As compensações são realizadas somente no início de cada mês. O conjunto de Estados participantes de cada ciclo é registrado para que a Federação saiba quais Estados devem enviar relatórios e confirmar o recebimento.

**Compensação Estadual:** Uma vez por mês, realiza uma requisição a cada Estado ativo para obter seu vetor de dívidas interestaduais e sua listagem de dívidas municipais. Após receber os relatórios dos Estados participantes do ciclo, calcula a compensação de cada um. O cálculo consiste em somar as quantidades de consultas e vacinas que os demais Estados devem ao Estado atual, subtrair as quantidades que o Estado atual deve aos demais Estados e descontar o total de obrigações municipais pendentes de períodos anteriores, informado pelo Estado no relatório mensal. Esse total é separado por tipo de serviço e permite que as obrigações municipais ainda não quitadas continuem sendo consideradas no cálculo estadual. Em seguida, soma o saldo resultante às 500 unidades inicialmente estabelecidas. O cálculo é realizado separadamente para consultas e vacinas. Por fim, envia a nova quantidade ao respectivo Estado.

Se o saldo calculado for positivo ou igual a zero, esse valor será utilizado como estoque estadual do novo período. Se for negativo, o estoque estadual disponível será considerado zero, e o valor absoluto do saldo será registrado como déficit estadual do ciclo, para conferência com as obrigações municipais resultantes da distribuição. As obrigações municipais que permanecerem sem quitação serão informadas pelo Estado no relatório do período seguinte e novamente consideradas no cálculo estadual. A Federação não descarta saldos negativos nem os transforma em créditos ou estoques disponíveis.

A compensação é realizada no nível estadual, cabendo ao Estado distribuir as unidades adicionais recebidas entre os Municípios responsáveis pelos atendimentos que originaram essas compensações.

Estados sem movimentações no período também devem responder às solicitações, informando seus vetores de dívidas zerados e listagens municipais vazias. Caso algum Estado não responda, a Federação mantém os dados recebidos e a etapa de compensação pendente. A Federação aguarda até 4 minutos pelo retorno do Estado. Após esse prazo, o Estado é considerado inativo no ciclo corrente, e as operações que dependam de seus dados permanecem pendentes. Quando retornar, o Estado continua o processamento a partir da última etapa persistida. Um Estado inativo não tem suas dívidas eliminadas nem é considerado quitado.

**Compensação Municipal:** Juntamente com o vetor de dívidas interestaduais, cada Estado também envia uma pilha de registros dos Municípios de outros Estados que possuem dívidas decorrentes de atendimentos realizados em seu território. Cada registro identifica o Estado e o ID global do Município de origem do usuário, além das quantidades de consultas e vacinas correspondentes. A Federação armazena esses registros em uma pilha, agrupando as dívidas referentes ao mesmo Município devedor.

Durante o cálculo da compensação estadual, a Federação também organiza os débitos municipais recebidos, separando-os de acordo com o Estado de origem dos usuários. Para cada Estado, agrupa as quantidades de consultas e vacinas devidas por seus Municípios, somando os registros provenientes de diferentes Estados credores quando corresponderem ao mesmo ID global de Município.

Após calcular a compensação estadual, envia ao respectivo Estado, juntamente com as novas quantidades de consultas e vacinas, a pilha dos Municípios de seu território que possuem débitos interestaduais, acompanhada das respectivas quantidades a serem descontadas. Os registros municipais identificam os Municípios exclusivamente por seus IDs globais.

A compensação municipal complementa a compensação estadual, permitindo que os Estados distribuam corretamente as unidades recebidas entre seus Municípios. Os débitos municipais já estão contabilizados no cálculo da compensação estadual, não devendo ser descontados novamente no nível da Federação.

**Encerramento da Compensação:** Considera-se a compensação como encerrada quando todos os Estados ativos participantes do ciclo confirmarem o recebimento da compensação. Após o fim da compensação, as estruturas temporárias utilizadas nos cálculos daquele ciclo podem ser resetadas. As obrigações pendentes, os registros necessários para ciclos incompletos e as informações de controle de transmições não devem ser apagados.

**Ordem:**
1. A Federação solicita os relatórios aos Estados participantes.
2. Cada Estado envia seu vetor de dívidas interestaduais e sua pilha de dívidas municipais.
3. A Federação valida os relatórios e calcula a compensação estadual e municipal.
4. A Federação envia a compensação ao Estado.
5. O Estado confirma o recebimento à Federação.
6. A Federação aguarda as confirmações de todos os Estados ativos participantes do ciclo.
7. Quando todos confirmarem, a Federação encerra o ciclo e reseta somente os acumuladores temporários daquele processamento.

**Observação:** A Federação deve verificar a consistência entre os vetores de dívidas estaduais e as listagens de dívidas municipais recebidas. Para cada Estado credor, Estado devedor e tipo de serviço, a soma das dívidas municipais deve corresponder à quantidade registrada no vetor de dívidas interestaduais correspondente. Se o saldo final de um Estado for menor que 0, o estoque estadual disponível será considerado 0. O déficit será conferido com os saldos municipais e com as obrigações municipais pendentes resultantes da distribuição. Essas obrigações permanecem registradas no Estado e são informadas à Federação nos relatórios posteriores, para serem descontadas das reposições seguintes até sua quitação.

**Persistência de Dados:** Mantém, em arquivos binários dedicados, os registros de dívidas interestaduais e municipais recebidos dos Estados, os totais de obrigações municipais pendentes informados por cada Estado e as informações necessárias para controlar a compensação mensal. Também persiste o conjunto de Estados participantes, os relatórios recebidos, as compensações enviadas, as confirmações e a última etapa concluída por Estado. Os registros são atualizados a cada alteração, evitando a perda de dados e a realização duplicada de compensações caso o processo seja encerrado inesperadamente.

---

## Estado

**Porta:** Única para cada Estado.  
**ID:** Inteiro único de até 5 bits.

Durante a execução do sistema no computador, serão executados 2 processos de Estado, cada um com seus 10 processos de Município associados. A implementação deverá permitir a execução de até 32 processos de Estado simultaneamente, conforme os Estados cadastrados na Federação.

Comunica-se com os Municípios e com a Federação.

Possui a função de coordenar a compensação dentro do Estado. No início da aplicação, conecta-se à Federação para indicar que é um Estado ativo.

Recebe as requisições dos Municípios por meio de RPC e registra as consultas e vacinações realizadas por usuários de outras cidades. Quando a cidade de origem do usuário pertence ao mesmo Estado, registra um crédito para o Município onde o serviço foi realizado e um débito para o Município de origem. Esses valores são registrados no vetor de dívidas intraestaduais de 20 posições, utilizando o ID global de cada Município para localizar sua posição correspondente.

Quando o usuário pertence a outro Estado, registra a ocorrência no vetor de dívidas interestaduais, separando as quantidades de consultas e vacinas e identificando o Estado de origem. Esse vetor é enviado à Federação quando solicitado, permitindo o cálculo da compensação interestadual.

O vetor de dívidas interestaduais possui 64 posições, com duas posições para cada um dos 32 Estados possíveis. Cada posição armazena a quantidade de consultas ou vacinas que o Estado identificado deve ao Estado atual. A posição 0 corresponde às consultas que o Estado 0 deve ao Estado atual; a posição 1 corresponde às vacinas que o Estado 0 deve; a posição 2 corresponde às consultas que o Estado 1 deve; a posição 3 corresponde às vacinas que o Estado 1 deve, e assim sucessivamente. A posição é calculada por `2 * ID_ESTADO + codigo_servico`, sendo 0 para consulta e 1 para vacina. As posições referentes ao próprio Estado não são utilizadas.

Além do registro no vetor de dívidas interestaduais, o Estado acumula o crédito do Município global que realizou o atendimento em um vetor fixo de 10 × 2 posições, identificando o Município pela sua posição na configuração local e o serviço pelo código correspondente. Esse crédito será considerado na distribuição mensal dos recursos recebidos da Federação.

**Compensação Municipal Intraestadual:** Uma vez por mês, após receber da Federação a nova quantidade de consultas e vacinas destinada ao Estado, calcula-se a compensação entre os Municípios, considerando os saldos acumulados no vetor de dívidas intraestaduais. Para cada Município, são consideradas as 50 unidades iniciais, acrescidas dos créditos e decrescidas dos débitos correspondentes, além das obrigações municipais pendentes de períodos anteriores. O estoque não utilizado no período anterior é desconsiderado; a reposição sempre utiliza 50 como base.

**Compensação Municipal Interestadual:** Além do registro dos créditos municipais referentes aos atendimentos realizados para usuários de outros Estados, o Estado mantém uma pilha de registros dos Municípios de origem desses usuários, identificando o Estado e o ID global do Município devedor, bem como as quantidades de consultas e vacinas correspondentes. Essa pilha é enviada à Federação juntamente com o vetor de dívidas interestaduais, quando solicitada, para que os débitos sejam encaminhados aos respectivos Estados de origem.

Uma vez por mês, ao receber a compensação da Federação, o Estado também recebe os débitos consolidados dos Municípios de seu território que possuem dívidas decorrentes de atendimentos realizados em outros Estados. Como a Federação já agrupa esses valores por Município devedor e tipo de serviço, o Estado armazena os débitos recebidos em um vetor fixo de 10 × 2 posições, indexado pela posição do Município na configuração local e pelo código do serviço. O Estado utiliza esses débitos juntamente com os créditos interestaduais armazenados no vetor local de 10 × 2 posições, os saldos intraestaduais e as obrigações municipais pendentes para calcular os novos estoques municipais. Dessa forma, os Municípios que realizaram atendimentos para usuários de outros Estados recebem as unidades correspondentes, enquanto os Municípios de origem desses usuários têm suas quantidades reduzidas.

A compensação municipal considera, para cada tipo de serviço, a base fixa de 50 unidades, acrescida do saldo intraestadual e dos créditos interestaduais, diminuída dos débitos interestaduais e das obrigações pendentes de períodos anteriores.

Se o saldo calculado para um Município for negativo, seu estoque disponível será definido como zero, e o valor absoluto do saldo será registrado como obrigação municipal pendente, identificada pelo ID global do Município e pelo tipo de serviço. Essa obrigação será descontada da base de 50 unidades nas reposições dos meses posteriores, até sua quitação. Os saldos positivos não utilizados no fim do mês não são transportados para o período seguinte.

**Encerramento da Compensação:** Considera-se a compensação como encerrada se todos os Municípios confirmarem o recebimento e a aplicação dos novos estoques. Após o fim da compensação, as estruturas temporárias utilizadas nos cálculos daquele ciclo devem ser resetadas. As obrigações municipais pendentes, os registros de transmições e os dados necessários à recuperação de um ciclo incompleto devem ser preservados.

**Ordem de processamento:**
1. Calcular os saldos municipais intraestaduais a partir do vetor de 20 posições.
2. Adicionar os créditos interestaduais.
3. Subtrair os débitos municipais interestaduais e as obrigações municipais pendentes de períodos anteriores.
4. Calcular os estoques disponíveis, mantendo como obrigações os saldos negativos.
5. Verificar a correspondência contábil entre os resultados municipais e o saldo estadual líquido recebido da Federação, considerando o estoque estadual disponível e o déficit estadual informado.
6. Enviar os novos estoques aos Municípios.
7. Aguardar as confirmações dos Municípios.

**Observação:** Ao finalizar os cálculos, o Estado verifica a correspondência contábil separadamente para consultas e vacinas. Para cada serviço, calcula a soma dos estoques municipais disponíveis e subtrai a soma das novas obrigações municipais pendentes. O resultado deve corresponder ao estoque estadual disponível recebido da Federação menos o déficit estadual informado pela Federação. Formalmente, para cada serviço `s`:

$$
R_{m,s}=50+I_{m,s}+C_{m,s}-D_{m,s}-P_{m,s}
$$

Em que `I` representa o saldo intraestadual do Município, `C` representa seu crédito interestadual, `D` representa seu débito interestadual e `P` representa sua obrigação municipal anterior. O estoque disponível e a nova obrigação do Município são calculados por:

$$
E_{m,s}=\max(0,R_{m,s})
$$

$$
O_{m,s}=\max(0,-R_{m,s})
$$

Como os saldos intraestaduais representam apenas redistribuições entre Municípios do mesmo Estado, sua soma deve ser zero. Assim, a conferência contábil estadual é:

$$
\boxed{\sum_m E_{m,s}-\sum_m O_{m,s}=E_{e,s}-D_{e,s}}
$$

Em que `E_{e,s}` representa o estoque estadual disponível recebido da Federação e `D_{e,s}` representa o déficit estadual informado para aquele serviço. Se o saldo estadual calculado pela Federação for negativo, o estoque estadual disponível será zero e o déficit será enviado como valor positivo. Portanto, o Estado não deve comparar a soma líquida dos resultados municipais somente com o estoque disponível: deve subtrair as obrigações municipais e comparar o resultado com o estoque estadual menos o déficit estadual. Caso exista divergência, a distribuição deve ser considerada inconsistente.

Durante o período de compensação, as novas requisições RPC vindas dos Municípios devem ser armazenadas em uma fila FIFO e processadas somente após a finalização da compensação. A fila preserva diretamente a ordem de chegada, sem necessidade de transferir os registros para uma pilha auxiliar.

**Processamento assíncrono das requisições:** Ao receber uma requisição de atendimento, o Estado valida o CRC32 e verifica o identificador da transmição. Em seguida, registra a requisição de forma persistente e retorna imediatamente ao Município uma resposta indicando que a transmição foi recebida e está pendente. A chamada RPC não permanece bloqueada durante a compensação ou durante o processamento posterior.

Quando a requisição puder ser processada, o Estado atualiza os registros de dívidas e créditos correspondentes e altera a situação da transmição para concluída ou rejeitada. O Município pode consultar o estado da transmição por meio de uma nova requisição RPC contendo seu ID global e o identificador da transmição. A confirmação definitiva informa o resultado do atendimento. O Município somente decrementa seu contador após receber a confirmação definitiva de que o atendimento foi processado.

Se o Estado receber novamente uma requisição com um identificador de transmição já registrado, não deverá contabilizá-la outra vez. Deverá retornar a situação já armazenada para aquele identificador. Assim, retransmissões causadas por perda de resposta não geram créditos ou débitos duplicados.

**Persistência de Dados:** Mantém, em arquivos binários dedicados, o vetor de dívidas interestaduais, o vetor de dívidas intraestaduais, os registros de compensações entre Municípios, os créditos municipais decorrentes de atendimentos realizados para usuários de outros Estados, as obrigações municipais pendentes e os registros das transmições recebidas. Também persiste os vetores fixos de créditos interestaduais, débitos interestaduais recebidos e obrigações municipais pendentes, a fila FIFO de requisições pendentes, o histórico de transmições com seus estados de processamento, as máscaras de controle de envio e confirmação dos Municípios e a última etapa concluída de cada compensação, atualizando os dados a cada alteração para permitir a retomada após encerramento inesperado.

---

## Município

**Porta:** Única para cada processo correspondente a um Município.  
**ID:** Inteiro único de até 13 bits, compartilhado de forma exclusiva entre todos os Municípios da Federação.

São 10 Municípios por Estado, cada um executado em um processo criado por meio de `fork`, com um ID global único associado a esse processo, permitindo reutilizar a mesma lógica de implementação. O identificador do serviço RPC de cada Município utiliza o próprio ID global do Município, garantindo que cada processo municipal possua uma identificação RPC única na Federação.

Comunica-se apenas com o Estado ao qual está associado.

Possui a função de oferecer consultas e vacinas aos usuários.

Se o usuário pertencer àquele Município, os contadores de consultas e vacinas são simplesmente decrementados após a confirmação definitiva do atendimento. Se o usuário pertencer a uma cidade diferente, mas do mesmo Estado, o contador também é decrementado após a confirmação, mas o Município se comunica com o Estado por meio de uma requisição informando o ID global do Município de origem do usuário. Caso o usuário pertença a outro Estado, a requisição enviada ao Estado também permite identificar o Estado e o ID global do Município de origem. A requisição identifica ainda o ID global do Município que realizou o atendimento, para que o Estado registre o crédito municipal correspondente e possa incluí-lo na próxima distribuição de recursos.

Toda requisição de atendimento possui um identificador de transmição único. O Município gera e persiste esse identificador antes de enviar a requisição. O identificador é formado pelo ID global do Município nos 13 bits mais significativos e por um contador sequencial persistente de 19 bits nos bits restantes; o contador é incrementado e persistido antes do envio. O identificador permite reconhecer retransmissões e impede que uma mesma solicitação seja contabilizada mais de uma vez.

Após receber uma requisição, o Estado retorna imediatamente uma resposta indicando que a transmição foi recebida e está pendente. O Município não mantém a chamada RPC bloqueada aguardando o processamento. Posteriormente, consulta o Estado por meio de uma requisição de consulta de situação, informando o identificador da transmição. Quando receber a confirmação definitiva de que o atendimento foi processado, decrementa o contador correspondente e persiste o novo valor. Se a transmição for rejeitada, o contador não é decrementado.

Caso a requisição seja enviada durante o período de compensação, o Município mantém o atendimento como pendente até que o Estado finalize a compensação e processe a solicitação. Enquanto estiver pendente, a requisição não será contabilizada como atendimento concluído. O Município mantém o registro das solicitações pendentes para impedir que uma mesma transmição seja enviada com um novo identificador.

Se o contador disponível atingir o valor 0, apenas retorna uma mensagem informando a indisponibilidade de consultas ou vacinas. Requisições pendentes também devem ser consideradas para impedir que várias solicitações reservem simultaneamente a mesma unidade: o Município controla separadamente o estoque disponível e as unidades reservadas por atendimentos ainda sem confirmação definitiva, sem decrementar o estoque efetivo antes da confirmação.

**Persistência de Dados:** O valor dos contadores é armazenado em um arquivo binário dedicado, onde cada processo possui seu próprio arquivo, atualizado a cada alteração. Além disso, quando o Município recebe os novos estoques do Estado, os valores atuais dos contadores são totalmente substituídos pelos valores recebidos. O estoque remanescente do período anterior não é acumulado. O arquivo também mantém os identificadores das transmições enviadas e seus estados, incluindo as requisições pendentes, o histórico de transmições concluídas ou rejeitadas e as unidades reservadas, para impedir duplicações e permitir a retomada após encerramento inesperado do processo. As reservas devem ser persistidas diretamente ou reconstruídas de forma confiável a partir das transmições que ainda estão pendentes.

**Acesso:** O Município atua como terminal de acesso ao sistema, sendo responsável por receber a solicitação do usuário e processá-la. O acesso é feito recebendo o ID de usuário e o tipo de serviço (consulta ou vacina). Os Municípios consumirão massas de teste (arquivos `.csv` com `user_id` e `service`), para simular o acesso de um cidadão ao Município. O campo `service` utiliza 0 para consulta e 1 para vacina.

---

## Estrutura de arquivos

- **`federacao/`:** implementação específica do servidor de Federação.
- **`estado/`:** implementação específica do Estado.
- **`municipio/`:** implementação específica do processo municipal e sua interface.
- **`comum/socket.c` e `.h`:** abrem e conectam os sockets TCP entre Federação e Estado.
- **`comum/mensagens_binarias.c` e `.h`:** definem os tipos de mensagem, codificam os campos binários e tratam os quadros TCP e o CRC32.
- **`comum/rpc.c` e `.h`:** implementam as chamadas ONC RPC entre Estado e Município.
- **`comum/persistencia_arquivos.c` e `.h`:** leem e gravam os arquivos binários usados para retomar a execução.
- **`comum/variaveis_gerais.c` e `.h`:** reúnem os códigos de serviço, as cotas iniciais, as funções de identificação e a função que prepara os sinais de encerramento.
- **`data/`:** persistência dos dados de execução do sistema, incluindo as pilhas, os vetores fixos, as obrigações pendentes, os históricos de transmições e os estados das compensações.
- **`usuarios/`:** arquivos `.csv` que representam os usuários acessando o sistema.
- **`demo/`:** `Makefile` que compila e executa o sistema localmente (veja [Como executar](#como-executar)), além dos executáveis, dados persistentes e `logs/` exclusivos da demo.
