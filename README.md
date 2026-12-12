# Especificação do Trabalho

**SO:** Linux ou WSL  
**Linguagem:** C (tipos padrão POSIX)  
**Protocolo:** RPC entre Município e Estado (pois o *bind* é automático) e Sockets entre Estado e Federação.  
**Verificação de Integridade:** Hash CRC32 enviado no payload de cada requisição para garantir a confiabilidade dos dados. Sempre que se receber uma requisição, deve-se verificar a integridade.

O sistema é subdividido em três níveis: Federação, Estado e Município, sendo cada um representado por um processo no computador durante o teste no computador; na versão final, a Federação é um servidor externo dedicado.

O ID do usuário é um `uint64_t`, no qual os primeiros 46 bits correspondem ao código único do usuário, os 5 bits seguintes correspondem ao código único do Estado e os 13 bits restantes correspondem ao código único do Município. O código numérico de cada Município é único em toda a Federação, e não apenas dentro de seu respectivo Estado. **[46/5/13]**, nessa exata ordem.

A identificação do Estado e do Município de origem do usuário é realizada por meio desse ID, utilizando operações *bitwise*. Sempre que um Município for identificado nas estruturas de dados, nos registros ou nas mensagens, deverá ser utilizado seu ID global, único em toda a Federação. Não devem ser utilizados identificadores municipais locais que possam se repetir entre Estados.

Os serviços possuem os seguintes códigos numéricos: **0 = consulta** e **1 = vacina**.

A Federação pode possuir até 32 Estados e, por padrão, cada Estado possui 10 Municípios.

O sistema consiste em um simulacro do DATASUS. Nesse sistema, cada Estado possui 500 vacinas e 500 consultas disponíveis, enquanto cada Município possui 50 vacinas e 50 consultas disponíveis.

Quando um usuário de outro Estado realiza uma consulta ou vacinação em um Município, o Estado onde o serviço foi realizado recebe da Federação mais uma consulta ou vacina no mês seguinte, enquanto a quantidade correspondente é decrescida do Estado de origem do usuário.

O mesmo princípio se aplica aos Municípios: quando um usuário de outra cidade realiza uma consulta ou vacinação, o Município onde o serviço foi realizado recebe mais uma consulta ou vacina no mês seguinte. Quando a cidade de origem pertence ao mesmo Estado, a quantidade correspondente é decrescida do Município de origem. Quando o Estado de origem é diferente, o Município que realizou o atendimento também recebe uma compensação, e a quantidade correspondente é decrescida do Município de origem.

A cada reposição mensal, cada Município utiliza **50 unidades como base fixa** para o cálculo de seu novo estoque. A quantidade que sobrou no contador do mês anterior é totalmente desconsiderada, não sendo acumulada para o período seguinte. O novo estoque é calculado a partir dessa base e das compensações e obrigações pendentes. A mesma regra de reposição fixa é aplicada a cada novo período: o estoque não utilizado não é transportado para o mês seguinte.

As quantidades que resultarem em saldo negativo não serão descartadas nem convertidas em estoque negativo disponível. Serão registradas como obrigações pendentes, permanecendo armazenadas para serem abatidas nas reposições dos meses posteriores até sua quitação. Essa regra é aplicada tanto às compensações estaduais quanto às municipais.

## Passagem Mensal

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

### Estruturas de Dados da Federação

A Federação mantém estruturas para identificar os Estados participantes, consolidar as dívidas interestaduais, agrupar as dívidas municipais e acompanhar as confirmações de recebimento. Sempre que uma coleção possuir quantidade variável de registros, deverá ser utilizada uma pilha. As únicas estruturas vetoriais fixas de dívidas mantidas pela Federação são o vetor de dívidas estaduais de 64 posições descrito a seguir.

#### 1. Vetor de Estados Ativos

Armazena os Estados cadastrados e as informações necessárias para estabelecer a comunicação com cada um. A capacidade máxima é de 32 Estados, mas somente os Estados participantes da execução são considerados ativos.

| ID do Estado | Situação | Conexão |
|---:|---|---|
| 0 | Ativo | Conexão do Estado 0 |
| 1 | Ativo | Conexão do Estado 1 |
| 2 | Não cadastrado | — |
| ... | ... | ... |
| 31 | Não cadastrado | — |

Cada elemento armazena o ID do Estado, a conexão correspondente e sua situação no ciclo mensal. A quantidade de Estados ativos é determinada pelos Estados cadastrados para aquela execução.

#### 2. Vetor de Dívidas Estaduais da Federação

A Federação mantém um vetor de 64 posições, com duas posições para cada um dos 32 Estados possíveis. Cada posição representa o saldo interestadual líquido de consultas ou vacinas de um Estado, após a consolidação dos relatórios recebidos e a consideração das obrigações municipais pendentes informadas pelo Estado. O vetor é definido conceitualmente como `int32_t dividas_estaduais[64]`.

A posição é calculada por:

`posicao = 2 * ID_ESTADO + codigo_servico`

Em que `codigo_servico` é 0 para consulta e 1 para vacina. Valores positivos representam saldo credor do Estado; valores negativos representam saldo devedor ou obrigação pendente. O cálculo é independente para consultas e vacinas.

| Posição | Estado | Serviço | Saldo representado |
|---:|---:|---|---|
| 0 | 0 | Consulta | Saldo líquido do Estado 0 em consultas |
| 1 | 0 | Vacina | Saldo líquido do Estado 0 em vacinas |
| 2 | 1 | Consulta | Saldo líquido do Estado 1 em consultas |
| 3 | 1 | Vacina | Saldo líquido do Estado 1 em vacinas |
| 4 | 2 | Consulta | Saldo líquido do Estado 2 em consultas |
| 5 | 2 | Vacina | Saldo líquido do Estado 2 em vacinas |
| ... | ... | ... | ... |
| 62 | 31 | Consulta | Saldo líquido do Estado 31 em consultas |
| 63 | 31 | Vacina | Saldo líquido do Estado 31 em vacinas |

Os registros bilaterais recebidos dos relatórios são mantidos separadamente em uma pilha, permitindo conferir a correspondência entre cada Estado credor, Estado devedor e tipo de serviço. O vetor de 64 posições armazena o saldo consolidado utilizado no cálculo da compensação estadual.

#### 3. Pilha de Registros de Dívidas Interestaduais

A Federação mantém uma pilha com os registros bilaterais extraídos dos relatórios dos Estados. Cada elemento identifica o Estado credor, o Estado devedor, o tipo de serviço e a quantidade correspondente.

| Estado credor | Estado devedor | Serviço | Quantidade |
|---:|---:|---|---:|
| 0 | 1 | Consulta | 3 |
| 0 | 1 | Vacina | 2 |
| 0 | 2 | Consulta | 1 |
| 1 | 0 | Consulta | 4 |
| 2 | 0 | Vacina | 2 |

A pilha permite conferir os valores consolidados no vetor de dívidas estaduais e manter os dados de origem necessários à validação dos relatórios.

#### 4. Pilha de Registros de Dívidas Municipais Recebidos

A Federação mantém os registros recebidos dos Estados credores. Cada elemento identifica o Estado que realizou o atendimento, o Estado de origem do usuário, o ID global do Município de origem e as quantidades de consultas e vacinas devidas.

| Estado credor | Estado devedor | ID global do Município devedor | Consultas | Vacinas |
|---:|---:|---:|---:|---:|
| 0 | 1 | 10 | 3 | 2 |
| 0 | 1 | 11 | 1 | 0 |
| 2 | 1 | 10 | 2 | 1 |
| 1 | 0 | 2 | 4 | 3 |
| 2 | 0 | 2 | 1 | 2 |

Os registros são inseridos na pilha à medida que são recebidos. Quando Estados credores diferentes informarem dívidas referentes ao mesmo Estado devedor e ao mesmo ID global de Município, as quantidades correspondentes serão somadas durante o agrupamento.

Após o agrupamento, a pilha encaminhada a cada Estado devedor contém, conceitualmente, os seguintes registros:

| Estado destinatário | ID global do Município devedor | Consultas a descontar | Vacinas a descontar |
|---:|---:|---:|---:|
| 1 | 10 | 5 | 3 |
| 1 | 11 | 1 | 0 |
| 0 | 2 | 5 | 5 |

O Estado destinatário recebe somente os débitos dos Municípios pertencentes ao seu território. A identificação dos Estados credores permanece nos registros mantidos pela Federação para permitir a conferência com os registros bilaterais de dívidas interestaduais.

#### 5. Vetor de Controle de Recebimento das Compensações

A Federação mantém um vetor de 32 posições com o estado de recebimento de cada Estado ativo. Esse controle é utilizado para saber se todos receberam a compensação enviada.

| ID do Estado | Relatório recebido | Compensação enviada | Recebimento confirmado |
|---:|---|---|---|
| 0 | Sim | Sim | Sim |
| 1 | Sim | Sim | Sim |
| 2 | Não cadastrado | — | — |
| ... | ... | ... | ... |

Cada elemento registra o ID do Estado, a situação do relatório, a situação do envio da compensação, a confirmação recebida e a última etapa concluída. A confirmação do Estado significa que ele recebeu a compensação da Federação. Não representa a conclusão da distribuição municipal interna, que é responsabilidade exclusiva do próprio Estado.

#### 6. Relação entre as Estruturas da Federação

A organização geral dos dados pode ser visualizada da seguinte forma:

```text
VETOR DE ESTADOS ATIVOS
        |
        +---- conexões e identificadores dos Estados
        |
        v
RELATÓRIOS RECEBIDOS DOS ESTADOS
        |
        +---- vetor de dívidas interestaduais de cada Estado
        +---- pilha de dívidas municipais de cada Estado
        |
        v
PILHA DE REGISTROS BILATERAIS DE DÍVIDAS INTERESTADUAIS
        |
        +---- Estado credor
        +---- Estado devedor
        +---- Serviço (0 = consulta; 1 = vacina)
        +---- Quantidade
        |
        v
VETOR DE DÍVIDAS ESTADUAIS DA FEDERAÇÃO (64 POSIÇÕES)
        |
        v
PILHA DE REGISTROS DE DÍVIDAS MUNICIPAIS
        |
        +---- Estado credor
        +---- Estado devedor
        +---- ID global do Município devedor
        +---- Consultas
        +---- Vacinas
        |
        v
AGRUPAMENTO POR ESTADO E ID GLOBAL DO MUNICÍPIO DEVEDOR
        |
        v
COMPENSAÇÃO ENVIADA AO ESTADO
        |
        +---- novo estoque estadual de consultas
        +---- novo estoque estadual de vacinas
        +---- lista de débitos municipais
        |
        v
VETOR DE CONTROLE DAS CONFIRMAÇÕES DOS ESTADOS
```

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

\[
R_{m,s}=50+I_{m,s}+C_{m,s}-D_{m,s}-P_{m,s}
\]

Em que `I` representa o saldo intraestadual do Município, `C` representa seu crédito interestadual, `D` representa seu débito interestadual e `P` representa sua obrigação municipal anterior. O estoque disponível e a nova obrigação do Município são calculados por:

\[
E_{m,s}=\max(0,R_{m,s})
\]

\[
O_{m,s}=\max(0,-R_{m,s})
\]

Como os saldos intraestaduais representam apenas redistribuições entre Municípios do mesmo Estado, sua soma deve ser zero. Assim, a conferência contábil estadual é:

\[
\boxed{\sum_m E_{m,s}-\sum_m O_{m,s}=E_{e,s}-D_{e,s}}
\]

Em que `E_{e,s}` representa o estoque estadual disponível recebido da Federação e `D_{e,s}` representa o déficit estadual informado para aquele serviço. Se o saldo estadual calculado pela Federação for negativo, o estoque estadual disponível será zero e o déficit será enviado como valor positivo. Portanto, o Estado não deve comparar a soma líquida dos resultados municipais somente com o estoque disponível: deve subtrair as obrigações municipais e comparar o resultado com o estoque estadual menos o déficit estadual. Caso exista divergência, a distribuição deve ser considerada inconsistente.

Durante o período de compensação, as novas requisições RPC vindas dos Municípios devem ser armazenadas em uma fila FIFO e processadas somente após a finalização da compensação. A fila preserva diretamente a ordem de chegada, sem necessidade de transferir os registros para uma pilha auxiliar.

**Processamento assíncrono das requisições:** Ao receber uma requisição de atendimento, o Estado valida o CRC32 e verifica o identificador da transmição. Em seguida, registra a requisição de forma persistente e retorna imediatamente ao Município uma resposta indicando que a transmição foi recebida e está pendente. A chamada RPC não permanece bloqueada durante a compensação ou durante o processamento posterior.

Quando a requisição puder ser processada, o Estado atualiza os registros de dívidas e créditos correspondentes e altera a situação da transmição para concluída ou rejeitada. O Município pode consultar o estado da transmição por meio de uma nova requisição RPC contendo seu ID global e o identificador da transmição. A confirmação definitiva informa o resultado do atendimento. O Município somente decrementa seu contador após receber a confirmação definitiva de que o atendimento foi processado.

Se o Estado receber novamente uma requisição com um identificador de transmição já registrado, não deverá contabilizá-la outra vez. Deverá retornar a situação já armazenada para aquele identificador. Assim, retransmissões causadas por perda de resposta não geram créditos ou débitos duplicados.

**Persistência de Dados:** Mantém, em arquivos binários dedicados, o vetor de dívidas interestaduais, o vetor de dívidas intraestaduais, os registros de compensações entre Municípios, os créditos municipais decorrentes de atendimentos realizados para usuários de outros Estados, as obrigações municipais pendentes e os registros das transmições recebidas. Também persiste os vetores fixos de créditos interestaduais, débitos interestaduais recebidos e obrigações municipais pendentes, a fila FIFO de requisições pendentes, o histórico de transmições com seus estados de processamento, as máscaras de controle de envio e confirmação dos Municípios e a última etapa concluída de cada compensação, atualizando os dados a cada alteração para permitir a retomada após encerramento inesperado.

### Estruturas de Dados do Estado

O Estado mantém estruturas independentes para as dívidas estaduais, as compensações municipais intraestaduais, os créditos e débitos municipais interestaduais, as obrigações pendentes, a fila de requisições pendentes, o histórico de transmições e o controle das confirmações dos Municípios. As coleções de tamanho variável que não possuem quantidade máxima previamente conhecida são representadas por pilhas, com exceção da fila FIFO de requisições pendentes e do histórico de transmições, que possui consulta indexada pelo identificador da transmição. As requisições pendentes são mantidas em uma fila FIFO, pois precisam ser processadas na ordem de chegada. Permanecem como vetores fixos o vetor de dívidas interestaduais de 64 posições, o vetor de dívidas intraestaduais de 20 posições e os vetores municipais de 10 × 2 posições para créditos interestaduais, débitos interestaduais recebidos e obrigações municipais pendentes. O controle de envio e confirmação dos estoques municipais é mantido por máscaras de bits, sem utilizar uma pilha ou uma coleção dinâmica.

#### 1. Vetor de Dívidas Interestaduais

É um vetor de 64 posições, com duas posições para cada um dos 32 Estados possíveis. Cada posição armazena uma quantidade de consultas ou vacinas devida ao Estado atual.

| Posição | Estado de origem da dívida | Serviço |
|---:|---|---|
| 0 | Estado 0 | Consulta |
| 1 | Estado 0 | Vacina |
| 2 | Estado 1 | Consulta |
| 3 | Estado 1 | Vacina |
| 4 | Estado 2 | Consulta |
| 5 | Estado 2 | Vacina |
| ... | ... | ... |
| 62 | Estado 31 | Consulta |
| 63 | Estado 31 | Vacina |

A posição é calculada por `2 * ID_ESTADO + codigo_servico`, sendo 0 para consulta e 1 para vacina. As posições referentes ao próprio Estado não são utilizadas para registrar dívidas contra si mesmo. O vetor é mantido com as 64 posições fixas, conforme definido na especificação.

#### 2. Vetor de Dívidas Intraestaduais

As compensações entre Municípios do mesmo Estado são organizadas em um vetor fixo de 20 posições, com duas posições para cada um dos dez Municípios associados ao Estado: uma para consultas e outra para vacinas. Cada posição armazena o saldo líquido do Município para aquele serviço. Valores positivos representam créditos do Município; valores negativos representam débitos do Município.

O vetor é definido conceitualmente como `int64_t dividas_intraestaduais[20]`. A posição é associada ao ID global do Município por meio da configuração dos dez Municípios pertencentes ao Estado. O ID global é mantido em todos os registros e mensagens; a posição do vetor é somente uma posição física de armazenamento, não um identificador municipal alternativo.

A posição é calculada por `2 * indice_configurado(ID_GLOBAL_MUNICIPIO) + codigo_servico`, em que `codigo_servico` é 0 para consulta e 1 para vacina. A função de configuração deve localizar o ID global correspondente entre os Municípios associados ao Estado.

**Exemplo para um Estado cujos Municípios possuem IDs globais de 0 a 9:**

| Posição | ID global do Município | Serviço | Saldo |
|---:|---:|---|---:|
| 0 | 0 | Consulta | +2 |
| 1 | 0 | Vacina | 0 |
| 2 | 1 | Consulta | -1 |
| 3 | 1 | Vacina | +3 |
| 4 | 2 | Consulta | 0 |
| 5 | 2 | Vacina | -2 |
| ... | ... | ... | ... |
| 18 | 9 | Consulta | +1 |
| 19 | 9 | Vacina | 0 |

Quando um Município realiza um atendimento para usuário de outro Município do mesmo Estado, o saldo do Município prestador é incrementado e o saldo do Município de origem é decrementado na posição correspondente ao tipo de serviço. Atendimentos para usuários do próprio Município não alteram esse vetor.

#### 3. Vetor de Créditos Municipais Interestaduais

Armazena os créditos pertencentes aos Municípios do Estado atual por atendimentos realizados para usuários de outros Estados. Como cada Estado possui dez Municípios e os créditos são acumulados por Município prestador e tipo de serviço, utiliza-se o vetor fixo `int32_t creditos_interestaduais[10][2]`. O primeiro índice corresponde à posição do Município na configuração local do Estado; o segundo corresponde ao código do serviço, sendo 0 para consulta e 1 para vacina.

| Índice local | ID global do Município prestador | Serviço 0 — Consulta | Serviço 1 — Vacina |
|---:|---:|---:|---:|
| 0 | 0 | 3 | 2 |
| 1 | 1 | 5 | 1 |
| 2 | 2 | 0 | 4 |
| 3 | 3 | 2 | 0 |
| ... | ... | ... | ... |
| 9 | 9 | 1 | 3 |

O ID global do Município é mantido na configuração do Estado e nos registros e mensagens. Para acessar o vetor, o sistema localiza esse ID na configuração e utiliza o índice local correspondente. Assim, não é necessário percorrer uma pilha para localizar o crédito de um Município, nem utilizar o ID global diretamente como índice do vetor. Essa estrutura não precisa identificar o Município de origem do usuário, pois essa informação é mantida separadamente na pilha de dívidas municipais interestaduais enviadas à Federação.

#### 4. Pilha de Dívidas Municipais Interestaduais Enviadas à Federação

Registra os Municípios de outros Estados cujos usuários foram atendidos pelos Municípios do Estado atual. Cada elemento identifica o Estado e o ID global do Município de origem do usuário e as quantidades correspondentes.

| Estado de origem | ID global do Município de origem | Consultas devidas | Vacinas devidas |
|---:|---:|---:|---:|
| 1 | 10 | 2 | 1 |
| 1 | 11 | 3 | 0 |
| 2 | 20 | 1 | 2 |
| 2 | 21 | 0 | 1 |

Atendimentos para usuários da mesma origem podem ser acumulados no mesmo registro. O Estado que realizou o atendimento é identificado pelo próprio processo remetente quando a Federação recebe a pilha.

#### 5. Vetor de Débitos Municipais Interestaduais Recebidos da Federação

Armazena os débitos dos Municípios do Estado atual referentes a atendimentos realizados em outros Estados. Como a Federação já agrupa as dívidas provenientes de diferentes Estados credores por Município devedor e tipo de serviço, utiliza-se o vetor fixo `int32_t debitos_interestaduais_recebidos[10][2]`. O primeiro índice corresponde à posição do Município na configuração local do Estado; o segundo corresponde ao código do serviço, sendo 0 para consulta e 1 para vacina.

| Índice local | ID global do Município devedor | Serviço 0 — Consulta | Serviço 1 — Vacina |
|---:|---:|---:|---:|
| 0 | 0 | 4 | 2 |
| 1 | 1 | 1 | 3 |
| 2 | 2 | 2 | 0 |
| 3 | 3 | 0 | 1 |
| ... | ... | ... | ... |
| 9 | 9 | 3 | 2 |

O ID global do Município permanece como identificador utilizado nas mensagens e nos registros. Para acessar o vetor, o Estado localiza o ID global na configuração dos dez Municípios e utiliza o índice local correspondente. Como a Federação envia os débitos já consolidados, não é necessário manter uma coleção dinâmica para agrupá-los novamente.

#### 6. Vetor de Obrigações Municipais Pendentes

Armazena os saldos negativos que não puderam ser compensados no período em que foram gerados. Como existem dez Municípios e dois serviços, e as obrigações são agrupadas por Município e tipo de serviço, utiliza-se o vetor fixo `int32_t obrigacoes_municipais_pendentes[10][2]`. O primeiro índice corresponde à posição do Município na configuração local do Estado; o segundo corresponde ao código do serviço, sendo 0 para consulta e 1 para vacina.

| Índice local | ID global do Município | Serviço 0 — Consulta | Serviço 1 — Vacina |
|---:|---:|---:|---:|
| 0 | 0 | 4 | 0 |
| 1 | 1 | 0 | 2 |
| 2 | 2 | 0 | 0 |
| 3 | 3 | 1 | 0 |
| ... | ... | ... | ... |
| 9 | 9 | 0 | 0 |

Na reposição mensal, a obrigação pendente é descontada da base fixa de 50 unidades do Município. Se o resultado continuar negativo, o valor restante é atualizado na mesma posição do vetor para o mês seguinte. Se for positivo ou igual a zero, a obrigação correspondente é quitada e a posição é zerada. Os valores de estoque que sobrarem ao fim do mês são desconsiderados e não são acumulados. O ID global do Município continua sendo utilizado nos registros e nas mensagens; o índice local é utilizado somente para acessar o vetor fixo.

#### 7. Cálculo Iterativo e Envio dos Estoques Municipais

O Estado não mantém uma tabela, pilha ou outra coleção com todos os estoques municipais calculados. O cálculo é realizado iterativamente, Município por Município, utilizando variáveis auxiliares para armazenar temporariamente os valores do serviço em processamento. Consultas e vacinas são calculadas separadamente.

Para cada Município, identificado sempre pelo seu ID global, o Estado obtém o saldo intraestadual correspondente no vetor de 20 posições e consulta os créditos interestaduais, os débitos interestaduais recebidos da Federação e as obrigações pendentes nos respectivos vetores de 10 × 2 posições. Para acessar essas estruturas, localiza o ID global do Município na configuração local e utiliza o índice correspondente. Com esses valores, calcula o resultado a partir da base fixa de 50 unidades:

`saldo = 50 + saldo_intraestadual + credito_interestadual - debito_interestadual - obrigacao_anterior`

Se o resultado for positivo ou igual a zero, ele corresponde ao novo estoque disponível do Município para aquele serviço. Se for negativo, o estoque disponível será zero e o valor absoluto será registrado como nova obrigação municipal pendente.

A conferência contábil deve ser concluída antes do envio dos novos estoques. Para isso, o Estado realiza uma primeira passagem pelos Municípios, recalculando os saldos com variáveis auxiliares e acumulando somente os totais necessários à verificação, separadamente para consultas e vacinas. A soma dos estoques disponíveis, descontada a soma das novas obrigações municipais pendentes, deve corresponder ao estoque estadual disponível recebido da Federação menos o déficit estadual informado para o mesmo serviço. Somente se essa igualdade for satisfeita o Estado realiza uma segunda passagem pelos Municípios, recalcula cada estoque com as mesmas variáveis auxiliares e envia imediatamente o resultado ao respectivo Município por RPC. Dessa forma, nenhum conjunto de estoques calculados precisa ser armazenado em uma estrutura intermediária.

As obrigações pendentes atualizadas devem ser persistidas durante o processamento. Os dados de entrada do ciclo e a etapa de envio também devem permanecer registrados até que todos os Municípios confirmem a aplicação dos novos estoques, permitindo retomar o processamento sem duplicar operações após uma interrupção.

#### 8. Fila FIFO de Requisições RPC Pendentes

Durante o período de compensação, as requisições recebidas dos Municípios são armazenadas em uma fila FIFO e processadas após a finalização da compensação. Cada registro contém o ID global do Município solicitante, o ID do usuário, o identificador da transmição, o tipo de serviço, o Estado de origem, o ID global do Município de origem e a situação do processamento. A fila contém somente transmições ainda pendentes de processamento; quando uma transmição é concluída ou rejeitada, ela é removida da fila, mas permanece registrada no histórico de transmições.

| Ordem de chegada | ID da transmição | ID global do Município solicitante | ID do usuário | Serviço | Estado de origem | ID global do Município de origem | Situação |
|---:|---:|---:|---|---|---:|---:|---|
| 1 | 1001 | 3 | ID do usuário A | Consulta (0) | 1 | 10 | Pendente |
| 2 | 1002 | 7 | ID do usuário B | Vacina (1) | 0 | 2 | Pendente |

A fila possui operações de inserção no final e remoção no início, preservando diretamente a ordem de chegada. Não é necessário utilizar uma pilha auxiliar. O Estado obtém o Estado e o ID global do Município de origem a partir do ID do usuário. O Município solicitante é identificado pelo ID global associado ao serviço RPC que originou a chamada.

O identificador da transmição é um `uint32_t` formado pelo ID global do Município nos 13 bits mais significativos e por um contador sequencial persistente de 19 bits nos bits restantes. O contador é incrementado e persistido antes do envio da requisição, garantindo identificadores distintos entre Municípios e após reinicializações. Uma requisição já registrada não pode ser contabilizada novamente. O Estado retorna imediatamente a situação pendente ao receber a requisição e, depois de processá-la, disponibiliza sua situação definitiva para consulta pelo Município.

As requisições só são contabilizadas após serem processadas. Enquanto estiverem pendentes, o Município não decrementa seu contador nem considera o atendimento concluído. A fila deve ser persistida para permitir a retomada após o encerramento inesperado do processo.

#### 9. Histórico de Transmições RPC

O Estado mantém um histórico persistente de todas as transmições recebidas, incluindo as que já foram concluídas ou rejeitadas e, portanto, removidas da fila FIFO de requisições pendentes. O histórico permite localizar uma transmição pelo seu identificador, consultar sua situação e impedir que retransmissões sejam contabilizadas novamente.

Cada registro contém, no mínimo, o ID da transmição, o ID global do Município solicitante, o ID do usuário, o tipo de serviço e a situação atual da transmição. Quando aplicável, também mantém o resultado do processamento ou o motivo da rejeição.

| ID da transmição | ID global do Município solicitante | Serviço | Situação |
|---:|---:|---|---|
| 1001 | 3 | Consulta (0) | Pendente |
| 1002 | 7 | Vacina (1) | Concluída |
| 1003 | 1 | Consulta (0) | Rejeitada |

O histórico pode ser implementado como uma tabela indexada pelo ID da transmição ou como um arquivo persistente de registros acompanhado de um índice de consulta pelo identificador. A consulta ao histórico não deve depender da posição da transmição na fila FIFO. Os registros permanecem armazenados mesmo após a conclusão ou rejeição, evitando a reutilização de identificadores e a contabilização duplicada de atendimentos.

#### 10. Controle de Envio e Confirmação dos Municípios

O Estado controla quais Municípios receberam os novos estoques e quais confirmaram sua aplicação. Como cada Estado possui dez Municípios configurados, esse controle é representado por duas máscaras de bits de 16 bits: `uint16_t municipios_com_estoque_enviado` e `uint16_t municipios_com_confirmacao`. Cada bit corresponde a um Município da configuração do Estado; a associação entre o bit e o Município é feita pelo ID global registrado na configuração. O ID global continua sendo utilizado nas mensagens e nos registros de comunicação. Para consultar ou alterar o estado de um Município, o sistema localiza seu ID global na configuração e utiliza a posição correspondente na máscara.

| ID global do Município | Estoques enviados | Aplicação confirmada |
|---:|---|---|
| 0 | Sim | Sim |
| 1 | Sim | Sim |
| 2 | Sim | Não |
| ... | ... | ... |
| 9 | Não | Não |

Um bit é ativado na máscara de envio quando o Estado transmite os novos estoques ao Município correspondente. O bit da máscara de confirmação é ativado quando o Município confirma que recebeu e aplicou os valores. Após todos os Municípios participantes confirmarem, o Estado considera concluída sua compensação municipal e pode resetar os acumuladores temporários utilizados naquele processamento. As obrigações pendentes e os registros necessários à recuperação não são apagados. Essa confirmação é interna ao Estado; não é enviada à Federação como confirmação de conclusão da distribuição municipal.

#### 11. Relação entre as Estruturas do Estado

```text
REQUISIÇÕES RPC DE ATENDIMENTO DOS MUNICÍPIOS
        |
        +---- durante a compensação: armazenar na FILA FIFO
        |
        +---- após a compensação: processar na ordem de chegada
        |
        +---- origem no mesmo Estado
        |         |
        |         v
        |   VETOR DE DÍVIDAS INTRAESTADUAIS (20 POSIÇÕES)
        |         |
        |         +---- saldos positivos dos Municípios credores
        |         +---- saldos negativos dos Municípios devedores
        |
        +---- origem em outro Estado
                  |
                  +---- VETOR DE DÍVIDAS INTERESTADUAIS (64 POSIÇÕES)
                  |
                  +---- VETOR DE CRÉDITOS INTERESTADUAIS (10 × 2)
                  |
                  +---- PILHA DE DÍVIDAS MUNICIPAIS ENVIADAS
                              |
                              v
                           FEDERAÇÃO
                              |
                              v
                  VETOR DE DÉBITOS INTERESTADUAIS RECEBIDOS (10 × 2)
                              |
                              v
                  VETOR DE OBRIGAÇÕES MUNICIPAIS PENDENTES (10 × 2)
                              |
                              v
                  CÁLCULO DOS ESTOQUES MUNICIPAIS
                              |
                              v
                  ENVIO DOS NOVOS ESTOQUES POR RPC
                              |
                              v
                  MÁSCARAS DE ENVIO E CONFIRMAÇÃO DOS MUNICÍPIOS

FILA FIFO DE REQUISIÇÕES PENDENTES
        |
        +---- transmições ainda não processadas
        |
        v
HISTÓRICO PERSISTENTE DE TRANSMIÇÕES
        |
        +---- transmições pendentes
        +---- transmições concluídas
        +---- transmições rejeitadas
```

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

### Estruturas de Dados do Município

Cada processo municipal mantém somente as informações referentes ao seu próprio Município, identificado pelo ID global. Assim, embora o Estado possua dez processos municipais associados, cada processo possui seus próprios contadores e arquivo de persistência.

#### 1. Identificação do Município

| Informação | Conteúdo |
|---|---|
| ID global do Município | Identificador único de até 13 bits em toda a Federação |
| ID do Estado | Identificador do Estado ao qual pertence |
| Identificador do serviço RPC | O próprio ID global do Município |
| Porta | Porta de comunicação do processo |
| Estado da conexão | Situação da comunicação com o Estado |

#### 2. Contadores de Estoque e Reservas

Cada Município mantém dois vetores de dois elementos, um para consultas e outro para vacinas. O índice corresponde diretamente ao código do serviço: 0 para consulta e 1 para vacina.

```c
int64_t estoque_disponivel[2];
int64_t estoque_reservado[2];
```

`estoque_disponivel` representa a quantidade total de unidades do serviço ainda não consumidas no período, enquanto `estoque_reservado` representa a parcela desse estoque comprometida com requisições que ainda não receberam confirmação definitiva do Estado. A quantidade que pode ser comprometida por novas requisições é calculada por:

\[
\text{Disponibilidade real}=\text{Estoque disponível}-\text{Estoque reservado}
\]

| Serviço | Código | Estoque-base mensal | Estoque disponível | Estoque reservado |
|---|---:|---:|---:|---:|
| Consultas | 0 | 50 | Quantidade não consumida | Quantidade comprometida em requisições pendentes |
| Vacinas | 1 | 50 | Quantidade não consumida | Quantidade comprometida em requisições pendentes |

Ao receber uma solicitação, o Município verifica se a disponibilidade real do serviço é maior que zero. Se houver unidade disponível, incrementa o contador de reservas antes de enviar a requisição ao Estado. Se não houver, retorna uma mensagem informando a indisponibilidade do serviço.

Quando o Estado confirmar definitivamente o atendimento, o Município decrementa em uma unidade tanto `estoque_disponivel` quanto `estoque_reservado`. Quando o Estado rejeitar a transmição, o Município decrementa somente `estoque_reservado`, mantendo inalterado o estoque disponível. Enquanto não houver confirmação definitiva, a unidade permanece reservada e não pode ser comprometida por outra solicitação.

Ao receber os novos estoques após a compensação mensal, o Município substitui integralmente os valores de `estoque_disponivel` pelos valores recebidos do Estado. As reservas associadas a transmições ainda pendentes não devem ser descartadas: o Município mantém ou reconstrói `estoque_reservado` a partir dos registros dessas transmições e verifica a disponibilidade real antes de aceitar novas solicitações. O estoque remanescente do período anterior não é acumulado.

#### 3. Informações da Requisição de Atendimento

Cada linha da massa de testes contém o ID do usuário e o tipo de serviço solicitado. Para comunicar o atendimento ao Estado, são utilizadas as seguintes informações:

| Informação | Origem | Finalidade |
|---|---|---|
| ID da transmição | Gerado a partir do ID global do Município e de um contador sequencial persistente | Identificar exclusivamente o atendimento e impedir duplicação |
| ID do Município prestador | Configuração do processo municipal | Identificar o Município que realizou o atendimento por seu ID global |
| ID do usuário | Arquivo CSV | Identificar o usuário e extrair Estado e Município de origem |
| Serviço | Arquivo CSV | Identificar consulta (0) ou vacina (1) |
| CRC32 | Cálculo sobre a mensagem | Permitir a verificação de integridade pelo Estado |

O ID global do Município prestador pode ser identificado pela própria configuração do processo municipal ou informado explicitamente na requisição. O ID do usuário permite obter os identificadores de origem por operações *bitwise*. O identificador de transmição é obrigatório para impedir que uma mesma requisição seja contabilizada mais de uma vez.

#### 4. Fila de Atendimentos Pendentes

Quando uma requisição é enviada ao Estado, o Município registra a transmição em uma fila local até receber sua confirmação definitiva. A fila contém exclusivamente as transmições que ainda estão pendentes. Quando uma transmição é concluída ou rejeitada, ela é removida da fila, mas seu registro permanece no histórico de transmições.

| Ordem de chegada | ID da transmição | ID global do Município | ID do usuário | Serviço | Situação |
|---:|---:|---:|---|---|---|
| 1 | 1001 | 3 | ID do usuário A | Consulta (0) | Pendente |
| 2 | 1002 | 7 | ID do usuário B | Vacina (1) | Pendente |

Enquanto a situação for pendente, o atendimento não é descontado do estoque disponível, mas sua unidade permanece contabilizada em `estoque_reservado`. Após a confirmação definitiva do Estado, o contador de estoque disponível é decrementado e a reserva correspondente é liberada. Se a transmição for rejeitada, somente a reserva é liberada.

A fila possui operações de inserção no final e remoção no início, preservando a ordem de chegada das solicitações pendentes. O identificador da transmição permanece associado ao atendimento no histórico mesmo após sua remoção da fila, para que uma repetição da requisição possa ser reconhecida e não gere um novo atendimento.

#### 5. Histórico de Transmições

O Município mantém um histórico persistente de todas as transmições enviadas ao Estado, incluindo as que já foram concluídas ou rejeitadas e removidas da fila de atendimentos pendentes. Esse histórico permite reconhecer retransmissões, consultar o resultado de solicitações anteriores e impedir que uma mesma solicitação seja enviada novamente com um identificador diferente.

Cada registro contém, no mínimo, o ID da transmição, o ID global do Município, o ID do usuário, o tipo de serviço e a situação da transmição. Também pode armazenar o resultado recebido do Estado e informações necessárias para reconstruir as reservas associadas às transmições que continuam pendentes.

| ID da transmição | ID global do Município | Serviço | Situação |
|---:|---:|---|---|
| 1001 | 3 | Consulta (0) | Pendente |
| 1002 | 7 | Vacina (1) | Concluída |
| 1003 | 1 | Consulta (0) | Rejeitada |

O histórico pode ser implementado como uma tabela indexada pelo ID da transmição ou como um arquivo persistente de registros acompanhado de um índice de consulta pelo identificador. A consulta ao histórico não depende da posição da transmição na fila FIFO. Os registros permanecem armazenados mesmo após a conclusão ou rejeição.

#### 6. Arquivo de Persistência do Município

Cada processo mantém um arquivo binário próprio, identificado pelo ID global do Município, contendo os estoques daquele Município, as reservas, a sequência de transmições e os registros necessários à recuperação.

| Arquivo | Conteúdo |
|---|---|
| `municipio_<ID_GLOBAL>.bin` | Estoque disponível de consultas e vacinas, estoque reservado, sequência de transmições e histórico dos atendimentos do Município identificado pelo ID global |

Cada processo acessa exclusivamente o arquivo correspondente ao seu próprio ID global. A sequência utilizada para gerar identificadores de transmição deve ser persistida para evitar reutilização de identificadores após reinicializações. As reservas devem permanecer consistentes com as transmições ainda pendentes, mesmo após o encerramento inesperado do processo.

---

## Estruturas de Comunicação entre os Níveis

As mensagens trocadas entre os processos devem possuir campos suficientes para identificar a origem, o destino e o conteúdo da operação. O CRC32 acompanha cada mensagem e é verificado pelo processo receptor. As estruturas abaixo representam a organização conceitual dos dados transmitidos; não definem uma representação binária específica nem exigem o envio direto de estruturas de memória.

### 1. Requisição de Atendimento — Município para Estado (RPC)

| Informação | Conteúdo |
|---|---|
| ID da transmição | Identificador único do atendimento |
| ID global do Município prestador | Município que realizou o atendimento |
| ID do usuário | Identificação completa do usuário |
| Tipo de serviço | Consulta (0) ou vacina (1) |
| CRC32 | Verificação de integridade da mensagem |

O Estado extrai o Estado e o ID global do Município de origem do usuário a partir do ID recebido. O Município prestador é identificado pela origem da chamada RPC ou informado explicitamente na requisição. O identificador da transmição é utilizado para reconhecer repetições e impedir a contabilização duplicada.

### 2. Resposta Inicial da Requisição — Estado para Município (RPC)

| Informação | Conteúdo |
|---|---|
| ID da transmição | Identificador da requisição recebida |
| Situação | Pendente, caso ainda não tenha sido processada |
| CRC32 | Verificação de integridade da resposta |

O Estado retorna essa resposta imediatamente após validar e registrar persistentemente a requisição. A resposta indica apenas que a solicitação foi recebida; não representa a confirmação definitiva do atendimento.

### 3. Consulta de Situação da Transmição — Município para Estado (RPC)

| Informação | Conteúdo |
|---|---|
| ID global do Município solicitante | Município que originou a transmição |
| ID da transmição | Transmição cuja situação será consultada |
| CRC32 | Verificação de integridade da mensagem |

O Município utiliza essa operação para consultar o andamento da solicitação sem manter a chamada RPC original bloqueada.

### 4. Resultado da Transmição — Estado para Município (RPC)

| Informação | Conteúdo |
|---|---|
| ID da transmição | Identificador da transmição consultada |
| Situação definitiva | Processada ou rejeitada |
| Resultado | Confirmação do atendimento ou motivo da rejeição |
| CRC32 | Verificação de integridade da resposta |

Quando a transmição estiver concluída, o Estado retorna sua situação definitiva. O Município somente decrementa seu contador após receber a indicação de que a transmição foi processada.

### 5. Relatório Mensal — Estado para Federação (Socket)

| Informação | Conteúdo |
|---|---|
| ID do Estado remetente | Estado que envia o relatório |
| Vetor de dívidas interestaduais | 64 posições, com consultas e vacinas devidas por cada Estado |
| Quantidade de registros municipais | Número de dívidas municipais informadas |
| Pilha de dívidas municipais | Estado de origem, ID global do Município de origem, consultas e vacinas |
| Total de obrigações municipais pendentes | Quantidades pendentes acumuladas no Estado, separadas por serviço |
| CRC32 | Verificação de integridade da mensagem |

### 6. Compensação Mensal — Federação para Estado (Socket)

| Informação | Conteúdo |
|---|---|
| ID do Estado destinatário | Estado que receberá a compensação |
| Novo estoque estadual de consultas | Quantidade calculada pela Federação |
| Novo estoque estadual de vacinas | Quantidade calculada pela Federação |
| Déficit estadual do ciclo | Valor negativo do saldo estadual, quando houver, para conferência com a distribuição municipal |
| Quantidade de débitos municipais | Número de Municípios que possuem débitos a receber |
| Pilha de débitos municipais | ID global do Município devedor, consultas e vacinas a descontar |
| CRC32 | Verificação de integridade da mensagem |

### 7. Atualização dos Estoques — Estado para Município (RPC)

| Informação | Conteúdo |
|---|---|
| ID global do Município destinatário | Município que receberá os novos estoques |
| Consultas disponíveis | Novo estoque de consultas |
| Vacinas disponíveis | Novo estoque de vacinas |
| Obrigações municipais pendentes | Valores que deverão ser descontados das reposições posteriores, quando houver |
| CRC32 | Verificação de integridade da mensagem |

### 8. Confirmações

As confirmações de recebimento mantêm o mesmo princípio de comunicação entre os níveis:

| Comunicação | Informação confirmada |
|---|---|
| Estado para Federação | Recebimento da compensação estadual enviada pela Federação |
| Município para Estado | Recebimento e aplicação dos novos estoques municipais |
| Município para Estado | Consulta da situação de uma transmição de atendimento |

A confirmação enviada pelo Estado à Federação não depende da conclusão da distribuição municipal. A Federação acompanha somente o recebimento de sua compensação pelos Estados ativos. O Estado, por sua vez, controla separadamente as confirmações dos seus Municípios e o estado de cada transmição de atendimento.

---

## Estrutura de Arquivos

- **`federacao/`:** implementação específica do servidor de Federação.
- **`estado/`:** implementação específica do Estado.
- **`municipio/`:** implementação específica do processo municipal e sua interface.
- **`comum/socket.c` e `.h`** abrem e conectam os sockets TCP entre Federação e Estado.
- **`comum/mensagens_binarias.c` e `.h`** definem os tipos de mensagem, codificam os campos binários e tratam os quadros TCP e o CRC32.
- **`comum/rpc.c` e `.h`** implementam as chamadas ONC RPC entre Estado e Município.
- **`comum/persistencia_arquivos.c` e `.h`** leem e gravam os arquivos binários usados para retomar a execução.
- **`comum/variaveis_gerais.c` e `.h`** reúnem os códigos de serviço, as cotas iniciais, as funções de identificação e a função que prepara os sinais de encerramento.
- **`data/`:** persistência dos dados de execução do sistema, incluindo as pilhas, os vetores fixos, as obrigações pendentes, os históricos de transmições e os estados das compensações.
- **`usuarios/`:** arquivos `.csv` que representam os usuários acessando o sistema.
- **`demo/Makefile`** compila o sistema.
- **[`demo/execucao_demo.md`](demo/execucao_demo.md)** reúne os comandos de compilação e execução.
