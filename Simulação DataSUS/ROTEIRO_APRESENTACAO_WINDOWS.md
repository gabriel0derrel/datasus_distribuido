# Roteiro de execução e apresentação no Windows com WSL2

## 1. Preparar o ZIP no Windows

1. No Explorador de Arquivos, extraia o ZIP para `C:\AED`. O ZIP cria a pasta `C:\AED\simulacro-datasus-revisao2_7_5` dentro de `C:\AED`.
2. Abra o PowerShell e identifique a distribuição WSL:

```powershell
wsl -l -v
wsl -l -q
```

Use uma distribuição Ubuntu configurada como WSL 2. O nome exibido por `wsl -l -q` será usado pelo Windows para acessar os arquivos Linux, se necessário.

## 2. Copiar o projeto para o sistema de arquivos Linux do WSL

Abra o Ubuntu pelo menu Iniciar e execute:

```sh
mkdir -p ~/SistemasDistribuidos/AED/validacao
cp -a /mnt/c/AED/simulacro-datasus-revisao2_7_5 \
  ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
```

O destino `simulacro-datasus-revisao2_7_5` é separado da pasta de trabalho anterior. Não copie por cima da pasta antiga: preserve-a para comparação e para manter seus logs de validação. Se o destino já existir, escolha outro nome vazio e atualize o caminho usado nos comandos abaixo.

É preferível compilar e executar dentro de `~/` no sistema de arquivos Linux, em vez de compilar diretamente em `/mnt/c`.

## 3. Instalar dependências e conferir RPC

No terminal Ubuntu/WSL:

```sh
sudo apt update
sudo apt install build-essential gcc make clang pkg-config \
  libtirpc-dev rpcbind rpcsvc-proto python3 iproute2 procps
sudo service rpcbind start
rpcinfo -p 127.0.0.1
```

A saída precisa incluir o programa `100000`, o `portmapper`.

## 4. Compilar e executar os testes automatizados

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
make clean
make -j"$(nproc)" all test build/test_rpc_bad_crc build/test_rpc_idempotency \
  CFLAGS='-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror'
```

Para executar de uma vez a compilação estrita, os testes unitários, o teste TCP e a integração ONC RPC, use o bloco condicional abaixo. Ele captura falhas sem encerrar o shell interativo mesmo que `set -e` esteja ativo:

```sh
if bash tests/validar_wsl.sh; then
  echo "VALIDACAO COMPLETA: SUCESSO"
else
  rc=$?
  echo "VALIDACAO COMPLETA: FALHOU (codigo $rc). Consulte evidencias/validacao/."
fi
```

O script grava um log em `evidencias/validacao/`. A integração inclui onze cenários Shell, além do teste TCP multiestado. `integration_csv_live_append.sh` verifica a inclusão de novas linhas numéricas depois que os processos já estão ativos. Não considere a integração aprovada se `rpcbind` não estiver ativo ou se algum cenário falhar.

## 4.1. Homologação final completa antes da entrega

A bateria acima é a validação rápida. Para executar todos os cenários em sequência — integração ONC RPC, espera real de 240 segundos, temporizador real de 300 segundos, analisadores estáticos e conferência de processos — execute o único comando abaixo na raiz da Revisão 2.7.5:

```sh
if bash tests/validar_homologacao_completa_wsl.sh; then
  echo "HOMOLOGACAO FINAL: APROVADA"
else
  rc=$?
  echo "HOMOLOGACAO FINAL: FALHOU (codigo $rc). Preserve evidencias/validacao/."
fi
```

Esse comando é intencionalmente demorado porque respeita os dois intervalos reais. Não digite `settle` durante o teste automático de 300 segundos nem reduza os prazos. Só considere o pacote homologado se o wrapper terminar com código zero e `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`.

## 5. Preparar uma demonstração manual limpa

Em um terminal WSL:

```sh
DEMO_DIR=$(mktemp -d "$HOME/simulacro-datasus-apresentacao.XXXXXX")
mkdir -p "$DEMO_DIR/usuarios"
printf '%s\n' "$DEMO_DIR" > "$HOME/simulacro-datasus-apresentacao.path"
printf 'user_id,service\n' > "$DEMO_DIR/usuarios/municipio_2.csv"
echo "Diretório: $DEMO_DIR"
```

Use sempre o mesmo diretório salvo em `simulacro-datasus-apresentacao.path` nos outros terminais. Não reutilize uma pasta com dados de outra demonstração.

### Terminal 1 — Federação

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
DEMO_DIR=$(cat "$HOME/simulacro-datasus-apresentacao.path")
./build/federacao --bind 127.0.0.1 --port 1701 \
  --interval-seconds 0 --data-dir "$DEMO_DIR/data"
```

### Terminal 2 — Estado 0

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
DEMO_DIR=$(cat "$HOME/simulacro-datasus-apresentacao.path")
./build/estado --id 0 --port 1800 --bind 127.0.0.1 \
  --anunciar 127.0.0.1 --federacao 127.0.0.1:1701 \
  --data-dir "$DEMO_DIR/data" --csv-dir "$DEMO_DIR/usuarios"
```

### Terminal 3 — Estado 1

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_5
DEMO_DIR=$(cat "$HOME/simulacro-datasus-apresentacao.path")
./build/estado --id 1 --port 1801 --bind 127.0.0.1 \
  --anunciar 127.0.0.1 --federacao 127.0.0.1:1701 \
  --data-dir "$DEMO_DIR/data" --csv-dir "$DEMO_DIR/usuarios"
```

Aguarde os dois Estados informarem que estão ouvindo e conectados à Federação. Cada Estado cria dez processos municipais. O arquivo de entrada é `usuarios/municipio_2.csv`, portanto o Município 2 do Estado 0 consumirá as solicitações.

## 6. Inserir dois atendimentos novos com os servidores ativos

Em um quarto terminal WSL, execute:

```sh
DEMO_DIR=$(cat "$HOME/simulacro-datasus-apresentacao.path")

# Pessoa 3, Estado de origem 0, Município de origem 0.
USER_CONSULTA=$(( (3 << 18) | (0 << 13) | 0 ))

# Pessoa 4, Estado de origem 1, Município de origem 10.
USER_VACINA=$(( (4 << 18) | (1 << 13) | 10 ))

# Acrescenta: 0 = consulta; 1 = vacina.
printf '%s,0\n%s,1\n' "$USER_CONSULTA" "$USER_VACINA" \
  >> "$DEMO_DIR/usuarios/municipio_2.csv"
```

Os IDs são sintéticos:

| Usuário | Origem | Serviço | Município prestador |
|---:|---|---|---:|
| 786432 | Estado 0 / Município 0 | `0` — consulta | 2 |
| 1056778 | Estado 1 / Município 10 | `1` — vacina | 2 |

Observe nos terminais estaduais as mensagens de atendimento e de sincronização. Não execute o repasse até os dois atendimentos aparecerem sincronizados e sem operações pendentes.

O append deve ser feito acrescentando bytes ao final do CSV. Evite abrir o arquivo e salvá-lo em um editor que possa substituir o arquivo inteiro: a implementação usa dispositivo, inode e deslocamento para continuar a leitura incremental.

## 7. Executar a passagem manual e conferir

No Terminal 1, digite `settle` uma única vez. Para esse cenário de teste, com os dois Estados participando e uma origem municipal por serviço, espera-se observar:

- Estado 0: 500 consultas e 501 vacinas;
- Estado 1: 500 consultas e 499 vacinas;
- Município 2 do Estado 0: crédito de uma consulta e uma vacina;
- confirmações dos dois Estados e dos dez Municípios de cada Estado.

Esses valores são o resultado esperado para esta entrada sintética específica. O cenário manual é didático e isolado. As massas CSV do pacote cobrem 20 Municípios globais dos Estados 0 e 1, com exemplos próprios, intraestaduais e interestaduais; os testes automatizados da Federação verificam também o agrupamento de dívidas por Município global.

## 8. Encerrar e coletar evidências

1. Salve capturas reais dos três terminais antes de encerrá-los.
2. Pressione `Ctrl+C` no Estado 0 e aguarde o encerramento dos Municípios filhos.
3. Pressione `Ctrl+C` no Estado 1 e aguarde o encerramento dos Municípios filhos.
4. Digite `quit` na Federação.
5. Confira `pgrep -a -x estado`, `pgrep -a -x federacao`, `ss -ltnp` e `rpcinfo -p 127.0.0.1`.
6. Preserve os arquivos `.bin`, os CSVs, o log da integração e seus hashes.

## 9. Como explicar a entrada ao professor

A especificação descreve o Município como terminal de acesso e define massas de teste CSV com `user_id` e `service`. Nesta entrega, a entrada observável é o append de uma linha no CSV municipal enquanto o processo está ativo; o Município a lê, registra a transação e a reserva em sua persistência e sincroniza a operação com o Estado via ONC RPC. O estoque só é consumido depois da confirmação definitiva. O PDF não exige uma janela gráfica com botões ou formulário. Não apresente o CSV como interface gráfica: explique que é o mecanismo de entrada de dados especificado.
