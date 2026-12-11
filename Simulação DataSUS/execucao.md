# Guia de instalação, execução, demonstração e validação

Este guia foi escrito para executar o simulacro em Ubuntu ou Ubuntu no WSL. Na demonstração local, Federação e Estados rodam em processos separados no mesmo computador; cada Estado cria dez processos municipais por `fork()`.

## 1. Requisitos

- Ubuntu Linux ou Ubuntu no WSL2.
- GCC, GNU Make e ferramentas POSIX.
- `libtirpc-dev`, `rpcbind` e `rpcsvc-proto` para ONC RPC/TI-RPC.
- Python 3 para os scripts de integração selecionarem portas TCP efêmeras.

Instale as dependências:

```sh
sudo apt update
sudo apt install build-essential gcc make clang pkg-config \
  libtirpc-dev rpcbind rpcsvc-proto python3 iproute2 procps
```

Inicie e confira o serviço de associação de portas:

```sh
sudo service rpcbind start
rpcinfo -p 127.0.0.1
```

A saída precisa listar o programa `100000` (`portmapper`). Durante a execução, aparecerão também os programas RPC exclusivos dos Estados e Municípios. Após o encerramento, esses programas da aplicação devem desaparecer; o `portmapper` pode permanecer ativo.

## 2. Obter a pasta do projeto e compilar

Entre na raiz que contém `Makefile`:

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_7
```

Esse é o caminho sugerido no procedimento de extração desta entrega. Se você escolher outro destino, ajuste o caminho antes de executar os comandos. Confira:

```sh
pwd
ls -la
```

Compile os executáveis e os testes com avisos tratados como erros:

```sh
make clean
make -j"$(nproc)" all test \
  build/test_rpc_bad_crc build/test_rpc_idempotency \
  CFLAGS='-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror'
```

Os executáveis principais são:

```text
build/federacao
build/estado
```

## 3. Executar o programa manualmente no mesmo computador

O exemplo usa dois Estados para demonstrar uma compensação intrastadual e outra interestadual. Os IDs são sintéticos. Para evitar misturar os dados da demonstração com dados de testes anteriores, crie uma pasta de execução nova:

```sh
DEMO_DIR=$(mktemp -d "$HOME/simulacro-datasus-demonstracao.XXXXXX")
mkdir -p "$DEMO_DIR/usuarios"
printf '%s\n' "$DEMO_DIR" > "$HOME/simulacro-datasus-demonstracao.path"

# O arquivo começa somente com o cabeçalho. Os atendimentos serão anexados
# depois que os processos municipais estiverem ativos.
printf 'user_id,service\n' > "$DEMO_DIR/usuarios/municipio_2.csv"
```

O ID de usuário tem a composição definida no enunciado: 46 bits para a pessoa, 5 para o Estado e 13 para o Município. Os valores serão sintéticos e não representam dados reais de pacientes. O campo `service` utiliza **0 para consulta** e **1 para vacina**.

### Terminal 1 — iniciar a Federação

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_7
DEMO_DIR=$(cat "$HOME/simulacro-datasus-demonstracao.path")
./build/federacao --bind 127.0.0.1 --port 1701 \
  --interval-seconds 0 --data-dir "$DEMO_DIR/data"
```

A Federação deve iniciar antes dos Estados. O intervalo padrão da implementação foi ajustado para 300 segundos (cinco minutos). `--interval-seconds 0` desativa o agendamento automático para esta demonstração controlada; nesse modo, `settle` antecipa um repasse e `quit` encerra o processo.

### Terminal 2 — iniciar o Estado 0

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_7
DEMO_DIR=$(cat "$HOME/simulacro-datasus-demonstracao.path")
./build/estado --id 0 --port 1800 --bind 127.0.0.1 \
  --anunciar 127.0.0.1 --federacao 127.0.0.1:1701 \
  --data-dir "$DEMO_DIR/data" --csv-dir "$DEMO_DIR/usuarios"
```

### Terminal 3 — iniciar o Estado 1

```sh
cd ~/SistemasDistribuidos/AED/validacao/simulacro-datasus-revisao2_7_7
DEMO_DIR=$(cat "$HOME/simulacro-datasus-demonstracao.path")
./build/estado --id 1 --port 1801 --bind 127.0.0.1 \
  --anunciar 127.0.0.1 --federacao 127.0.0.1:1701 \
  --data-dir "$DEMO_DIR/data" --csv-dir "$DEMO_DIR/usuarios"
```

Cada Estado cria dez processos municipais. O endereço de loopback é apropriado somente para o ensaio na mesma máquina.

### Terminal 4 — informar atendimentos depois da inicialização

Com os três processos já ativos, abra outro terminal WSL. O arquivo `municipio_2.csv` já existe e contém somente o cabeçalho. Anexe duas solicitações novas:

```sh
DEMO_DIR=$(cat "$HOME/simulacro-datasus-demonstracao.path")

# Pessoa 3: origem Estado 0 / Município 0; será atendida no Município 2.
USER_INTRASTADUAL=$(( (3 << 18) | (0 << 13) | 0 ))

# Pessoa 4: origem Estado 1 / Município 10; será atendida no Município 2.
USER_INTERESTADUAL=$(( (4 << 18) | (1 << 13) | 10 ))

# 0 = consulta; 1 = vacina.
printf '%s,0\n%s,1\n' "$USER_INTRASTADUAL" "$USER_INTERESTADUAL" \
  >> "$DEMO_DIR/usuarios/municipio_2.csv"
```

O arquivo será consumido incrementalmente pelo Município 2. Nos terminais dos Estados, observe as mensagens `consulta/vacina registrada` e, depois, `operação <id> confirmada`. Aguarde as duas confirmações definitivas antes de liquidar.

**Importante:** para acrescentar novas linhas com o processo ativo, use `printf ... >> arquivo` ou outro método de append. Evite abrir e salvar o CSV em programas que substituam o arquivo inteiro, pois a implementação acompanha o inode e o deslocamento do arquivo para controlar o checkpoint.

Volte ao Terminal 1 e digite:

```text
settle
```

A Federação coleta os relatórios, confere a correspondência entre os vetores estaduais e os registros de dívidas municipais, agrupa os débitos por ID global do Município e envia a nova distribuição com estoque, déficit e débitos municipais. Os Municípios recebem a cota por RPC. Neste cenário simples, a saída esperada é Estado 0 com 500 consultas e 501 vacinas, e Estado 1 com 500 consultas e 499 vacinas. O teste `tests/integration_federation_protocol.py` cobre separadamente dois Estados e a agregação de dívidas municipais globais provenientes de mais de um credor.

## 4. Como parar e conferir o encerramento

Pressione `Ctrl+C` nos Terminais 2 e 3, um Estado por vez. O Estado solicita o encerramento dos Municípios por RPC e aguarda os filhos. Depois, digite `quit` no Terminal 1 ou pressione `Ctrl+C`.

Confira:

```sh
pgrep -a -x estado || echo "Nenhum processo Estado ativo"
pgrep -a -x federacao || echo "Nenhuma Federação ativa"
ss -ltnp | grep -E ':200[0-9][0-9]|:201[0-9][0-9]|:203[0-9][0-9]' \
  || echo "Nenhuma porta municipal correspondente em escuta"
rpcinfo -p 127.0.0.1
```

O `rpcbind` pode continuar executando, mas os programas RPC dos Municípios/Estados encerrados devem ser desregistrados.

## 5. Persistência: onde os dados ficam

Com `--data-dir "$DEMO_DIR/data"`, o projeto armazena:

```text
$DEMO_DIR/data/
├── federacao/
│   └── repasse_persistente.bin
├── estado_0/
│   └── estado_persistente.bin
├── estado_1/
│   └── estado_persistente.bin
└── municipios/
    ├── municipio_0.bin
    ├── municipio_1.bin
    ├── ...
    └── municipio_19.bin
```

Os CSVs ficam em `$DEMO_DIR/usuarios/municipio_<ID_GLOBAL>.csv`.

- A Federação persiste o ID do ciclo, a fase, os Estados participantes, as tabelas coletadas, as cotas calculadas e as confirmações dos Estados.
- O Estado persiste dívidas, compensações, sequências de idempotência e o corte/plano do ciclo, incluindo as confirmações individuais dos dez Municípios.
- O Município persiste estoques, ciclo de repasse aplicado, última cota, cursor do CSV, diário de atendimentos e fila de operações remotas pendentes.

**Não apague os arquivos `.bin` quando houver operações pendentes ou um ciclo de repasse ativo.** Para começar um cenário limpo, pare todos os processos e escolha outro `--data-dir` vazio. A troca do diretório preserva os dados do cenário anterior.

## 6. CSV incremental e indisponibilidade

O Município consome o arquivo `municipio_<ID_GLOBAL>.csv` no início e verifica periodicamente se novas linhas foram anexadas. **Todas as solicitações**, inclusive quando o usuário pertence ao próprio Município prestador, recebem um identificador de transação, reservam uma unidade, são registradas persistentemente e seguem pelo ONC RPC até o Estado. O Estado retorna a situação inicial pendente; o Município consulta a situação e só decrementa o estoque depois da confirmação definitiva. Se a origem for o próprio Município, o Estado conclui a operação sem criar dívida intraestadual ou interestadual artificial.

As linhas precisam estar completas e terminar com `\n`; uma linha final incompleta não avança o cursor. Ao anexar a parte que falta e a quebra de linha, ela é processada uma vez. O pacote inclui 20 massas CSV sintéticas (Municípios globais 0 a 19 para os Estados 0 e 1), cada uma com cabeçalho e exemplos de atendimento próprio, intraestadual e interestadual. Para demonstrações manuais isoladas, pode-se criar um CSV vazio com apenas o cabeçalho, como no exemplo da seção 3.

Se o Estado cair, mas os processos municipais permanecerem vivos, as solicitações já registradas permanecem em fila persistente; elas não são tratadas como atendimentos concluídos. Quando o Estado volta com o mesmo `--data-dir`, ele procura reconectar os processos municipais sobreviventes e restabelece o RPC; as operações são reenviadas com o mesmo identificador.

### Reservas na virada mensal

A cota recebida do Estado representa o saldo livre da nova competência. Para preservar uma operação que já estava reservada, o Município mantém `estoque_disponivel = nova_cota + estoque_reservado`; assim, `estoque_disponivel - estoque_reservado` corresponde exatamente à nova cota livre. Quando o Estado confirma a operação pendente, o Município decrementa tanto o total disponível quanto a reserva. Se o Estado rejeitar, apenas a reserva é liberada. A regra evita perder uma unidade já comprometida quando a nova cota é zero ou menor que o número de operações pendentes.

Se o próprio computador do Município perder energia, não há atendimento enquanto ele está desligado. Ao voltar, o processo recupera apenas o que já foi confirmado no armazenamento persistente antes da queda. Nenhum mecanismo de software pode garantir dados que ainda estavam apenas em memória/cache não persistido.

## 7. Testes automatizados

Testes unitários (não exigem RPC ativo):

```sh
make test
python3 tests/check_csv_fixtures.py
```

Validação completa de build, testes unitários, protocolo TCP e integração real ONC RPC (exige `rpcbind`):

```sh
if bash tests/validar_wsl.sh; then
  echo "VALIDACAO COMPLETA: SUCESSO"
else
  rc=$?
  echo "VALIDACAO COMPLETA: FALHOU (codigo $rc). Consulte evidencias/validacao/."
fi
```

O script registra a saída datada em `evidencias/validacao/`. Para homologação final — incluindo os ensaios reais de 240 e 300 segundos, Clang, GCC e verificação de processos residuais — execute a rotina consolidada:

```sh
if bash tests/validar_homologacao_completa_wsl.sh; then
  echo "HOMOLOGACAO FINAL: APROVADA"
else
  rc=$?
  echo "HOMOLOGACAO FINAL: FALHOU (codigo $rc). Preserve evidencias/validacao/."
fi
```

A rotina só retorna código zero quando todas as etapas terminam com sucesso. Não reduza os prazos reais nem use `settle` no ensaio automático de 300 segundos.

Para rodar apenas a integração depois de compilar:

```sh
if make integration 2>&1 | tee "$HOME/integracao-simulacro-datasus.log"; then
  echo "INTEGRACAO: SUCESSO"
else
  rc=$?
  echo "INTEGRACAO: FALHOU (codigo $rc). Log: $HOME/integracao-simulacro-datasus.log"
fi
```

A integração utiliza diretórios temporários próprios e limpa os processos iniciados pelo teste. Ela contém onze cenários Shell, além do teste TCP com dois Estados executado antes dos cenários:

1. atendimento do próprio Município com ID transacional, reserva persistente, RPC, consulta de situação e confirmação definitiva, sem gerar dívida municipal artificial;
2. atendimento RPC entre Municípios diferentes, rejeição de CRC inválido, compensação e repasse;
3. Estado de origem não cadastrado e dívida preservada;
4. queda do Estado, atendimento offline e retransmissão idempotente;
5. persistência de 256 dívidas interestaduais no vetor `int32_t[64]`, sem truncamento em 255;
6. compensação de 256 dívidas entre dois Estados, incluindo cotas 244/756 e obrigação municipal pendente de 206 consultas;
7. queda do Estado depois de persistir o plano e antes da primeira cota;
8. queda do Estado depois de cinco ACKs municipais;
9. queda do Estado depois de o Município persistir uma cota, mas antes de o Estado gravar o ACK;
10. queda da Federação depois dos ACKs estaduais e antes de fechar o diário;
11. append de duas linhas numéricas (0 e 1) em CSV depois da inicialização dos Estados e Municípios.

Os scripts usam variáveis de ambiente `DATASUS_TEST_PAUSE_*` apenas para criar pontos determinísticos de interrupção. Não defina essas variáveis durante a demonstração normal.

## 8. Compilação com sanitizadores e análise estática

AddressSanitizer e UndefinedBehaviorSanitizer:

```sh
make clean
make -j"$(nproc)" all test build/test_rpc_bad_crc build/test_rpc_idempotency \
  CFLAGS='-std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer' \
  LDFLAGS='-fsanitize=address,undefined'
ASAN_OPTIONS='detect_leaks=1:halt_on_error=1' \
UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1' make integration
```

Clang Static Analyzer:

```sh
for f in common/*.c common/rpc_service.c federacao/*.c \
         estado/*.c municipio/*.c tests/*.c; do
  clang --analyze -std=c11 -D_POSIX_C_SOURCE=200809L \
    $(pkg-config --cflags libtirpc) -Iinclude -Iinclude/common -Iinclude/municipio \
    -Wall -Wextra -Wpedantic -Xanalyzer -analyzer-output=text "$f" || exit 1
done
```

GCC `-fanalyzer`:

```sh
for f in common/*.c common/rpc_service.c federacao/*.c \
         estado/*.c municipio/*.c tests/*.c; do
  gcc -std=c11 -O0 -g -Wall -Wextra -Wpedantic -fanalyzer \
    -D_POSIX_C_SOURCE=200809L $(pkg-config --cflags libtirpc) \
    -Iinclude -Iinclude/common -Iinclude/municipio -c "$f" \
    -o "/tmp/$(basename "$f").o" || exit 1
done
```

Depois de testar com sanitizadores, volte a gerar os executáveis normais:

```sh
make clean
make -j"$(nproc)" all test \
  CFLAGS='-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror'
```

## 9. Execução final com Federação em servidor externo

A especificação prevê a Federação em servidor dedicado e porta 80 na aplicação final. O valor padrão 1701 é conveniente para testes locais. Em uma instalação final controlada, inicie a Federação no host dedicado, por exemplo:

```sh
sudo ./build/federacao --bind 0.0.0.0 --port 80 \
  --interval-seconds 300 --data-dir /var/lib/simulacro-datasus
```

Em cada host estadual, inicie `rpcbind`, compile a aplicação e execute o Estado com um endereço anunciável alcançável pelo servidor da Federação. Exemplo ilustrativo para Estado 0:

```sh
sudo service rpcbind start
./build/estado --id 0 --port 1800 --bind 0.0.0.0 \
  --anunciar <IP_REDE_DO_ESTADO> \
  --federacao <IP_DO_SERVIDOR_FEDERACAO>:80 \
  --data-dir /var/lib/simulacro-datasus \
  --csv-dir /var/lib/simulacro-datasus/csv
```

Substitua os marcadores pelos endereços efetivamente configurados. O servidor da Federação precisa conseguir abrir uma conexão TCP com o endereço e a porta anunciados pelo Estado. Configure o firewall para permitir o tráfego TCP da Federação para a porta de cada Estado e as conexões de registro dos Estados para o servidor da Federação. O tráfego RPC Município–Estado é local ao host estadual nesta arquitetura: cada processo municipal e o processo Estado rodam na mesma máquina e usam `rpcbind` para descobrir as portas RPC.

A porta 80 é privilegiada em sistemas Unix; execute com permissões apropriadas ou configure a capacidade `CAP_NET_BIND_SERVICE`. Não exponha o simulacro à Internet: o projeto não implementa autenticação nem TLS e utiliza CRC32 apenas para detectar corrupção acidental.

## 10. Regras de interpretação dos resultados

- `make test` não comprova transporte RPC real; somente `make integration` valida o `rpcbind`, os serviços e os cenários de integração.
- Um teste com `SIGKILL` do processo Estado simula a queda do coordenador, não a perda física de energia do host inteiro.
- O mecanismo de repasse é recuperável e idempotente por ciclo e por participante; não é uma transação ACID global que atomiza fisicamente várias máquinas.
- Registre saídas reais, diretórios temporários relevantes e hashes de logs depois de executar no WSL. Não edite, simule ou recrie capturas para o relatório.


### Configuração dos IDs globais dos Municípios

A associação entre Estado e seus dez Municípios está centralizada em `include/common/municipality_config.h`, na tabela `DATASUS_MUNICIPALITY_GLOBAL_IDS[32][10]`. Cada entrada contém o ID global de 13 bits; o índice da coluna é apenas a posição física local do vetor. O código resolve o Estado e a posição local por busca nessa configuração, sem inferir a propriedade do Município por divisão ou resto por dez. A configuração é validada na inicialização para rejeitar IDs fora de 13 bits ou duplicados. Ao alterar a tabela, mantenha a mesma configuração compilada nos processos da Federação e dos Estados.


A confirmação da Federação registra somente que o Estado recebeu e persistiu a compensação. A distribuição dos dez estoques municipais e seus ACKs é uma etapa independente, persistida e retomável pelo Estado; ela não retém a confirmação estadual nem o encerramento da etapa da Federação.
