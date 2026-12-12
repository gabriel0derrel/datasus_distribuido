# Demo local

Esta demo compila os mesmos fontes do projeto, mas mantém os executáveis,
arquivos persistentes e logs dentro de `demo/`. O `Makefile` principal e os
fontes do projeto não são modificados. Os CSVs de exemplo são reutilizados de
`../usuarios/`, sem cópias.

## Requisitos

No Debian/Ubuntu ou WSL:

```sh
sudo apt update
sudo apt install build-essential pkg-config libtirpc-dev rpcbind
sudo service rpcbind start
```

## Compilar

Na raiz do repositório:

```sh
make -C demo
```

## Executar em três terminais

Rode cada comando a partir da raiz do repositório. Cada processo também
registra sua saída padrão e seus erros em um arquivo separado dentro de
`demo/logs/`. A saída dos Municípios filhos fica junto ao log do Estado que
os iniciou.

Terminal 1 — Federação:

```sh
make -C demo federacao
```

Terminal 2 — Estado 0:

```sh
make -C demo estado-0
```

Terminal 3 — Estado 1:

```sh
make -C demo estado-1
```

Para acompanhar todos os logs em outro terminal:

```sh
make -C demo logs
```

Encerre os processos com `Ctrl+C`.

Os logs capturam todas as mensagens que os programas já emitem, incluindo
estoques atualizados, serviços indisponíveis, etapas do ciclo e erros. O
código atual não registra uma linha para cada solicitação concluída com
sucesso; adicionar esse nível de rastreamento exigiria instrumentar o código
principal ou manter uma cópia instrumentada separada.

## Recomeçar do zero

Pare os três processos antes de limpar os dados persistentes e logs exclusivos
da demo:

```sh
make -C demo reset
```

Isso não remove `data/` nem `logs/` da raiz do projeto. Para apagar apenas os
executáveis e objetos da demo:

```sh
make -C demo clean
```
