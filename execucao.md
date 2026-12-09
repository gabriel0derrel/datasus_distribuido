# Compilação e execução

Execute os comandos a partir da raiz do projeto.

## Compilar

Em Debian/Ubuntu ou WSL com Ubuntu, instale as dependências e inicie o
`rpcbind`, responsável por localizar as portas dos serviços RPC:

```sh
sudo apt install build-essential pkg-config libtirpc-dev rpcbind
sudo systemctl start rpcbind
```

Se o sistema não usar `systemd`, inicie com `sudo service rpcbind start`.

```sh
make
```

Os programas compilados ficam em `build/federacao` e `build/estado`. Cada
processo de Estado inicia seus dez Municípios automaticamente.

## Arquivos CSV de exemplo

O diretório `usuarios/` contém os 20 arquivos `municipio_<ID_GLOBAL>.csv`
do exemplo com os Estados 0 e 1. Cada arquivo tem 12 solicitações sintéticas
e o cabeçalho `user_id,service`. O serviço é `0` para consulta e `1` para
vacina.

Cada Estado administra dez Municípios. O código calcula o ID global como
`10 * ID_ESTADO + indice_local`, com índice local de 0 a 9. Assim, o Estado 0
usa os IDs 0 a 9, o Estado 1 usa 10 a 19 e o Estado 31 usa 310 a 319. Os
vetores municipais de 10 × 2 pertencem a cada Estado, com uma linha por
Município local e duas colunas para os serviços.

## Executar localmente

Abra três terminais na raiz do projeto. Inicie primeiro a Federação:

```sh
./build/federacao
```

Em outro terminal, inicie o Estado 0:

```sh
./build/estado --id 0 --federacao 127.0.0.1:1701
```

Em um terceiro terminal, inicie o Estado 1:

```sh
./build/estado --id 1 --federacao 127.0.0.1:1701
```

Município e Estado comunicam-se por ONC RPC, com XDR e CRC32 no payload.
As portas RPC são escolhidas pela biblioteca e descobertas pelo `rpcbind`.
O programa RPC municipal é `0x20000000 + ID_GLOBAL`; o estadual é
`0x30000000 + ID_ESTADO`, ambos na versão 1. A Federação continua usando TCP.

Os dados persistentes são gravados em `data/`. Mantenha esse diretório ao
reiniciar os processos para retomar os dados e as etapas já registradas.

O mês avança a cada cinco minutos. Depois de quatro minutos sem resposta,
o Estado é considerado inativo, mas conserva sua etapa pendente para retomar
quando retornar. Os Estados disponíveis continuam participando dos períodos.

Para uma execução nova, use `--data-dir OUTRO_DIRETORIO` em todos os processos.
Arquivos binários de versões anteriores do protótipo têm formato diferente e
são recusados; mantenha os diretórios anteriores se precisar preservá-los.

Encerre cada processo com `Ctrl+C`.

## Federação em outro computador

Na máquina dedicada, execute `./build/federacao --port 80`, com permissão
para escutar essa porta. Em cada máquina de Estado, use
`--federacao ENDERECO_DA_FEDERACAO:80 --anunciar ENDERECO_DO_ESTADO`.
A conexão TCP é aberta pelo Estado e permanece aberta para os relatórios,
compensações e confirmações. `--port` define sua porta TCP local
(padrão: 1800 + ID do Estado). A Federação não abre uma segunda conexão
para o Estado.
