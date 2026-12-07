# Especificação do Trabalho

**SO:** Linux ou WSL  
**Linguagem:** C padrão POSIX  
**Protocolo:** RPC entre Município e Estado (pois o *bind* é automático) e Sockets entre Estado e Federação.  
**Verificação de Integradade:** Hash CRC32 enviado no payload de cada requisição para garantir a confiabilidade dos dados. Sempre que se receber uma requisição, deve-se verificar a integridade.

O sistema é subdividido em três níveis: Federação, Estado e Município, sendo cada um representado por um processo no computador durante o teste no computador, na versão final a Federanção é um servidor externo dedicado.

O ID do usuário é um `uint64_t`, no qual os primeiros 46 bits correspondem ao código único do usuário, os 5 bits seguintes correspondem ao código único do Estado e os 13 bits restantes correspondem ao código único do Município. O código numérico de cada Município é único em toda a Federação, e não apenas dentro de seu respectivo Estado. **[46/5/13]** nessa exata ordem.

A identificação do Estado e do Município de origem do usuário é realizada por meio desse ID, utilizando operações *bitwise*.

A Federação pode possuir até 32 Estados e, por padrão, cada Estado possui 10 Municípios.

O sistema consiste em um simulacro do DATASUS. Nesse sistema, cada Estado possui 500 vacinas e 500 consultas disponíveis, enquanto cada Município possui 50 vacinas e 50 consultas disponíveis.

Quando um usuário de outro Estado realiza uma consulta ou vacinação em um Município, o Estado onde o serviço foi realizado recebe da Federação mais uma consulta ou vacina no mês seguinte, enquanto a quantidade correspondente é decrescida do Estado de origem do usuário.

O mesmo princípio se aplica aos Municípios: quando um usuário de outra cidade realiza uma consulta ou vacinação, o Município onde o serviço foi realizado recebe mais uma consulta ou vacina no mês seguinte. Quando a cidade de origem pertence ao mesmo Estado, a quantidade correspondente é decrescida do Município de origem.
Quando o estado de origem é diferente, o município também recebe uma compensação.

## Federação

**Porta:** 80 (aplicação final, com servidor externo dedicado à Federação); 1701 ou outra (para testes no computador).

Comunica-se apenas com os Estados.

Possui a função de realizar a distribuição e a compensação interestadual de consultas e vacinas.

Uma vez por mês, realiza uma requisição a cada Estado para obter sua tabela de dívidas. Após receber as respostas de todos os Estados conectados, calcula a compensação de cada um. Esse cálculo consiste em somar a quantidade de consultas e vacinas realizadas para usuários de outros Estados (em relação ao estado em que se está calculando a compensação), subtrair dessa quantidade o número de dívidas existentes do estado atual com cada um dos demais Estados e, em seguida, somar o valor resultante às 500 unidades inicialmente estabelecidas. Por fim, envia a nova quantidade ao respectivo Estado em que se está realizando o calculo.
A compensação é realizada no nível estadual, cabendo ao Estado distribuir as unidades adicionais recebidas entre os Municípios responsáveis pelos atendimentos que originaram essas compensações.

## Estado

**Porta:** Única para cada Estado.  
**ID:** Inteiro único de até 5 bits.

Na aplicação final, haverá 1 processo; durante os testes no computador, haverá 2 processos. Cada processo de Estado possui 10 processos de Município associados.

Comunica-se com os Municípios e com a Federação.

Possui a função de coordenar a compensação dentro do Estado.

Recebe as requisições dos Municípios por meio de RPC e registra as consultas e vacinações realizadas por usuários de outras cidades. Quando a cidade de origem do usuário pertence ao mesmo Estado, registra um crédito para o Município onde o serviço foi realizado e um débito para o Município de origem, de modo que, no mês seguinte, o primeiro receba mais uma consulta ou vacina disponível, enquanto o segundo tenha sua quantidade reduzida em uma unidade.

Quando o usuário pertence a outro Estado, registra a ocorrência na tabela de dívidas interestaduais, separando as quantidades de consultas e vacinas e identificando o Estado de origem. Essa tabela é enviada à Federação quando solicitada, permitindo o cálculo da compensação interestadual.

A tabela de dívidas consiste em um vetor de `uint8_t` com 64 posições, no qual a posição 0 corresponde ao número de consultas que o Estado 0 está devendo, a posição 1 corresponde ao número de vacinas que o Estado 0 está devendo, a posição 2 corresponde ao número de consultas que o Estado 1 está devendo, e assim sucessivamente. O Valor da posição significa o que aquele estado deve ao estado atual.

Além do registro na tabela de dívidas interestaduais, o Estado registra um crédito de consulta/vacina para o Município que realizou o atendimento, identificando o tipo de serviço e a quantidade correspondente. Esse crédito será considerado na distribuição mensal dos recursos recebidos da Federação.

Uma vez por mês, após receber da Federação a nova quantidade de consultas e vacinas destinada ao Estado, calcula a distribuição entre os Municípios, considerando os créditos e débitos acumulados nas compensações internas, bem como os créditos municipais decorrentes de atendimentos realizados para usuários de outros Estados (50 + compensações - dividas do municipio com outros municipios). Dessa forma, as unidades adicionais recebidas da Federação em decorrência desses atendimentos são destinadas aos respectivos Municípios que prestaram os serviços. Em seguida, envia a cada Município, por meio de RPC, os novos valores de consultas e vacinas disponíveis, substituindo os contadores anteriores.

**Permanência de Dados:** Mantém, em arquivos binários dedicados, as tabelas de dívidas interestaduais e os registros de compensações entre Municípios, incluindo os créditos municipais decorrentes de atendimentos realizados para usuários de outros Estados, atualizando-os a cada alteração para evitar a perda dos dados caso o processo seja encerrado inesperadamente.

## Município

**Porta:** Única para cada processo correspondente a um Município.  
**ID:** Inteiro único de até 13 bits, compartilhado de forma exclusiva entre todos os Municípios da Federação.

São 10 Municípios por Estado, cada um executado em um processo criado por meio de `fork`, com um ID único associado a esse processo, permitindo reutilizar a mesma lógica de implementação.

Comunica-se apenas com o Estado ao qual está associado.

Possui a função de oferecer consultas e vacinas aos usuários.

Se o usuário pertencer àquele Município, os contadores de consultas e vacinas são simplesmente decrementados. Se o usuário pertencer a uma cidade diferente, mas do mesmo Estado, o contador também é decrementado, mas o Município se comunica com o Estado por meio de uma requisição informando a cidade de origem do usuário. Caso o usuário pertença a outro Estado, o contador é decrementado e a requisição enviada ao Estado também informa o Estado de origem. A requisição também deve permitir identificar o Município que realizou o atendimento, para que o Estado registre o crédito municipal correspondente e possa incluí-lo na próxima distribuição de recursos.

Se o contador atingir o valor 0, apenas retorna uma mensagem informando a indisponibilidade de consultas ou vacinas.

**Permanência de Dados:** O valor dos contadores é armazenado em um arquivo binário dedicado, atualizado a cada alteração. Além disso, quando o Município recebe o valor do repasse do Estado, o valor atual do contador é totalmente substituído pelo valor recebido. O armazenamento em arquivo tem a finalidade de mitigar a perda de dados mantidos em memória caso o servidor (nesse caso, o processo) seja encerrado inesperadamente.

O Município atua como terminal de acesso ao sistema, sendo responsável por receber a solicitação do usuário e processá-la. O acesso é feito recebendo o ID de usuário e o tipo de serviço (Consulta e Vacina).
Os municípios comsumirão arquivos de teste (.csv com user_id e service).

## Estrutura de Arquivos

- federacao/: implementação específica do servidor de Federação.
- estado/: implementação específica do Estado.
- municipio/: implementação específica do processo municipal e sua interface.
- common/: contratos e utilitários compartilhados (model, protocol, network e persistence), com seus testes unitários.
- data/: persistência dos dados de execução do sistema.
- Makefile: compilação do sistema.
- execucao.md: instruções de compilação e execução.

Cada pasta de camada contém apenas a lógica correspondente; os contratos e utilitários comuns ficam separados em common/. Não há diretórios src/ ou include/.
