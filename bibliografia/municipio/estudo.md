Estudo da parte de Município

Este texto explica, com palavras simples, as ações mais importantes do
Município no programa. O Município é um processo que representa uma cidade.
Ele recebe pedidos de consulta ou vacina, conversa com o Estado e guarda seus
estoques e pedidos para poder continuar depois de uma interrupção.

O programa do Município tem dois papéis na comunicação. Para enviar pedidos de
atendimento, ele chama o Estado por RPC. Para receber os novos estoques que o
Estado calculou, ele fica esperando uma chamada RPC do Estado. Por isso, o
processo municipal precisa continuar ligado mesmo depois de terminar de ler o
arquivo de entrada.

Quando o Estado inicia um Município, a função executar_municipio prepara o
processo. Primeiro ela abre os dados que já foram salvos em outra execução.
Depois registra o serviço RPC do Município, avisa ao Estado que está pronto e
começa a trabalhar com o arquivo CSV. Quando os pedidos terminam de ser
resolvidos, o Município não fecha: fica ativo esperando futuras atualizações de
estoque.

A função consumir_csv abre o arquivo daquele Município e lê uma linha de cada
vez. O arquivo contém um identificador de usuário e um número que informa o
serviço. O serviço zero significa consulta e o serviço um significa vacina.
O cabeçalho não é um pedido e é ignorado.

Para cada linha, processar_linha_csv confere se os dados fazem sentido. Ela
verifica se o identificador do usuário é válido, se o serviço é conhecido e se
há uma unidade livre daquele serviço. Uma unidade livre é o estoque disponível
menos as unidades já reservadas para pedidos que ainda esperam resposta.

Se não houver unidade livre, o Município informa que o serviço está
indisponível e não cria um atendimento. Se houver, ele cria um número de
transmição, guarda o pedido, reserva uma unidade e salva tudo antes de falar com
o Estado. Salvar primeiro é importante: se o programa parar logo depois, ele
ainda sabe que aquele pedido existia e não cria outro número para o mesmo
pedido ao reler o arquivo.

O número da transmição identifica um pedido específico. Parte do número
identifica o Município e o restante é uma sequência que aumenta a cada pedido.
Assim, dois Municípios não precisam usar os mesmos números. O número da
transmição também permite ao Estado reconhecer um pedido repetido e evitar que
ele conte o mesmo atendimento duas vezes.

Depois de registrar os pedidos do CSV, o Município usa enviar_requisicao para
mandar cada pedido pendente ao Estado. A resposta inicial quer dizer que o
Estado recebeu o pedido. Ela não quer dizer que o atendimento já foi feito.
O Estado pode estar ocupado com a reposição mensal e deixar o pedido aguardando.

Para descobrir o resultado, `consultar_transmicao` pergunta ao Estado qual é a
situação daquele número de transmição. `processar_eventos` acompanha a resposta
e atende as chamadas de reposição no mesmo laço. Se a resposta ainda for
pendente, o Município espera um pouco e pergunta novamente. Se o processo
reiniciar, ele pode reenviar o mesmo número, que o Estado reconhece.

Quando chega uma resposta final, concluir_transmicao atualiza os contadores. Se
o Estado confirma o atendimento, o Município reduz o estoque disponível em
uma unidade e libera a reserva. Se o Estado rejeita o pedido, a reserva é
liberada, mas o estoque disponível não é reduzido. Enquanto o resultado não
chega, a unidade reservada não pode ser prometida a outra pessoa.

O Estado também chama o Município para entregar os estoques do novo mês.
aplicar_estoques confere se a mensagem é para aquele Município e se o ciclo é
válido. Então substitui o estoque antigo pelos valores novos, guarda as
obrigações pendentes e salva o número do ciclo. Só depois de salvar confirma
ao Estado que recebeu e aplicou a atualização. Se a mesma mensagem chegar de
novo, o número do ciclo ajuda a não aplicar a reposição duas vezes.

Os dados são salvos no arquivo próprio do Município. salvar_dados grava os
estoques, as reservas, as transmições, a fila de pedidos pendentes e a posição
já lida no CSV. carregar_dados lê esse arquivo quando o processo começa. Na
primeira execução, se ainda não existe arquivo, os estoques começam com 50
consultas e 50 vacinas.

validar_dados_municipais confere se o arquivo salvo é coerente antes de o
programa confiar nele. Por exemplo, verifica se os números de transmição
pertencem ao Município, se a fila contém exatamente os pedidos pendentes e se
a quantidade reservada combina com esses pedidos. Se os dados não combinarem,
o programa informa um erro em vez de continuar com um estoque incorreto.

Uma forma simples de entender o fluxo inteiro é acompanhar esta ordem:

1. O Estado inicia o processo municipal.
2. O Município carrega seus dados e registra o serviço RPC.
3. O Município lê o CSV e confere cada pedido.
4. Para cada pedido possível, salva uma transmição e reserva uma unidade.
5. O Município envia os pedidos ao Estado e consulta os resultados.
6. Quando o Estado confirma, o Município consome a unidade; se rejeita,
   somente libera a reserva.
7. Depois de concluir os pedidos, o Município continua ligado.
8. No ciclo mensal, recebe e salva os novos estoques e confirma ao Estado.

Para testar na mesma máquina, o rpcbind precisa estar ativo antes de iniciar os
programas. Depois, compile o projeto com `make -C demo`, inicie a Federação e então
inicie um Estado. O Estado cria os processos municipais e cada um lê o CSV
correspondente ao seu ID. Os comandos completos e as opções estão em
[`demo/execucao_demo.md`](../../demo/execucao_demo.md).

Ao estudar o código, é útil começar por executar_municipio para entender a
ordem geral. Depois acompanhe consumir_csv e processar_linha_csv para ver como
um pedido nasce. Em seguida leia enviar_requisicao,
consultar_transmicao e concluir_transmicao para entender a conversa com o
Estado. Por fim, veja aplicar_estoques, carregar_dados, salvar_dados e
validar_dados_municipais para entender como o Município recebe a reposição e
preserva o que sabe quando o processo é reiniciado.
