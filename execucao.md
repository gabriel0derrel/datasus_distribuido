# Compilação e execução

## Requisitos

- Linux ou WSL com compilador C (cc ou GCC) e make.
- A porta configurada na Federação e as portas dos Estados devem estar acessíveis entre os processos.

## Compilar

Na raiz do projeto:

    make

Os executáveis serão criados em build/federacao e build/estado.

Os contratos de protocolo, modelo, rede e persistência compartilhados pelas camadas ficam em common/.

## Testes unitários

Para compilar e executar os testes do layout do ID e da integridade CRC32:

    make test

## Preparar os CSVs

Crie data/csv/municipio_<ID>.csv para cada Município que receberá entradas. O cabeçalho é opcional; cada linha de dados tem o ID do usuário e o serviço:

    mkdir -p data/csv

Exemplo do conteúdo de data/csv/municipio_0.csv:

    user_id,service
    262144,consulta
    262145,vacina

Os serviços aceitos são consulta, consultas, vacina, vacinas, 1 (consulta) e 2 (vacina). Linhas vazias, comentários iniciados por # e o cabeçalho user_id,service são ignorados.

Os Municípios possuem códigos globais de 0 a 319: o Estado 0 usa 0 a 9, o Estado 1 usa 10 a 19, e assim por diante. O arquivo municipio_0.csv é consumido pelo Município 0.

O ID de usuário é montado assim:

    user_id = (codigo_pessoa << 18) | (codigo_estado << 13) | codigo_municipio

O código da pessoa ocupa 46 bits, o Estado ocupa os 5 bits seguintes e o Município ocupa os 13 bits finais. Por exemplo, 262145 representa uma pessoa de código 1, Estado 0 e Município 1.

Os CSVs são lidos uma vez quando o processo municipal inicia. O Município permanece ativo depois do fim do arquivo para receber atualizações de cotas do Estado.

Ao reiniciar os processos, os arquivos CSV presentes são lidos novamente. Mova ou remova os CSVs já consumidos antes de reiniciar para não repetir os atendimentos; os estoques permanecem salvos em data/.

## Executar em uma máquina

Inicie a Federação primeiro:

    ./build/federacao --bind 0.0.0.0 --port 1701 --interval-seconds 60

Em outros terminais, inicie os Estados. As portas padrão são 1800 + ID:

    ./build/estado --id 0 --federacao 127.0.0.1:1701
    ./build/estado --id 1 --federacao 127.0.0.1:1701

Cada processo de Estado cria 10 processos de Município. A Federação inicia o repasse ao completar o intervalo configurado. No exemplo, o intervalo é de 60 segundos. Para antecipar o repasse, digite settle no terminal da Federação. Com --interval-seconds 0, os repasses ocorrem somente quando esse comando é digitado. Digite quit para encerrar a Federação.

Cada Município abre uma porta TCP local exclusiva, calculada como 20000 + seu código global (20000 a 20319). O Estado usa essas conexões para as chamadas RPC. A comunicação entre Federação e Estado usa a porta indicada no cadastro do Estado.

O intervalo padrão é de 30 dias. Para usar a porta 80 da configuração final, inicie a Federação com --port 80; em um sistema que reserva portas baixas, isso exige as permissões apropriadas.

## Executar em máquinas diferentes

Inicie cada Estado ouvindo em uma porta exclusiva e anuncie um endereço alcançável pela Federação:

    ./build/estado --id 3 --port 1803 --bind 0.0.0.0 \
      --anunciar 192.0.2.30 --federacao 198.51.100.10:1701

--anunciar deve conter o endereço IP ou nome que a Federação usará para conectar-se de volta ao Estado. Libere a porta do Estado no firewall. O endereço 127.0.0.1 é adequado apenas para processos na mesma máquina.

## Persistência

O diretório padrão é data/. Ele é criado automaticamente e contém:

- estado_<ID>/dividas_interestaduais.bin: vetor de 64 posições uint8_t, com consulta e vacina para cada Estado de origem.
- estado_<ID>/compensacoes_municipais.bin: saldos internos entre Municípios e créditos por atendimentos feitos para usuários de outros Estados.
- municipios/municipio_<ID>.bin: estoque persistente de consultas e vacinas do Município.

As gravações são feitas por arquivo temporário e substituição atômica. Ao receber o repasse mensal, cada Município substitui seus contadores pelas novas cotas. Como o vetor de dívidas especificado usa uint8_t, uma posição que já contém 255 ocorrências não aceita outra até o próximo repasse.

Use --data-dir para escolher outro diretório de persistência e --csv-dir para apontar os CSVs para outra pasta.
