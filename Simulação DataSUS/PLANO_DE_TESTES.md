# Plano de testes — Revisão 2.7.8

## 1. Build limpo e compilação estrita

```sh
make clean
make -j"$(nproc)" all test build/test_rpc_bad_crc \
  build/test_rpc_idempotency build/seed_expired_federation \
  CFLAGS='-std=c11 -O2 -g -Wall -Wextra -Wpedantic -Werror -MMD -MP'
```

Critério: fontes C próprios compilam sem warnings; todos os testes unitários terminam com código zero.

## 2. Testes unitários

`make test` executa:

- `test_model`: campos do ID `[46/5/13]`, serviços e índices;
- `test_protocol`: framing TCP, serialização, CRC32 e persistência auxiliar;
- `test_municipality_recovery`: reservas, fila offline, recuperação, CSV incremental, migração municipal e snapshot legado com reserva pendente na virada mensal;
- `test_municipality_history_index`: histórico persistente, índice por ID e independência da FIFO;
- `test_municipality_cycle_reservations`: caminho real de marcação persistente, reload, confirmação/rejeição de reserva herdada e rejeição no ciclo corrente;
- `test_domain`: IDs transacionais 13/19, pilhas dinâmicas, dívidas acima de 255, reservas e FIFO;
- `test_state_transactions`: compensações, idempotência, fila FIFO com campos completos, histórico independente, persistência, rejeição recuperável, migrações legadas e cálculo contábil iterativo;
- `test_state_migrations`: snapshots e arquivos legados do Estado;
- `test_federation_migrations`: diário da Federação, vetor de 64 posições, controle por Estado, pilhas, consistência, obrigações, déficit e retorno pós-prazo.

## 3. Massas CSV incluídas

```sh
python3 tests/check_csv_fixtures.py
```

Critério: 20 arquivos `usuarios/municipio_<ID_GLOBAL>.csv`, com cabeçalho `user_id,service` e 60 solicitações sintéticas válidas, verificando origem própria, outro Município do mesmo Estado e outro Estado.

## 4. Integração TCP da Federação

```sh
python3 tests/integration_federation_protocol.py
python3 tests/integration_federation_deadline_recovery.py
```

Critério: dois Estados simulados trocam relatórios e compensações por sockets TCP; CRC, pilhas, agrupamento de Município global, cotas, déficit, ACK, persistência, consumo do prazo e retomada devem passar.

## 5. Integração ONC RPC no WSL

Requer `rpcbind`, `rpcsvc-proto`, `libtirpc-dev` e `rpcinfo` ativos:

```sh
sudo service rpcbind start
rpcinfo -p 127.0.0.1
if make integration; then
  echo 'INTEGRACAO: SUCESSO'
else
  rc=$?
  echo "INTEGRACAO: FALHOU (codigo $rc)"
fi
```

A integração inclui os cenários de atendimento próprio, RPC entre Municípios, CRC inválido, idempotência, Estado não cadastrado, recuperação de Estado/Municípios, limite e recuperação de dívidas, interrupções antes/depois do envio/ACK, recuperação da Federação e leitura incremental de CSV. O guard verifica os 13 roteiros e helpers antes de iniciar cenários RPC.

## 6. Ensaio real de indisponibilidade e retorno (240 segundos)

```sh
sudo service rpcbind start
if make integration-temporal; then
  echo 'PRAZO 240s: SUCESSO'
else
  rc=$?
  echo "PRAZO 240s: FALHOU (codigo $rc)"
fi
```

Critério: a Federação inicia ciclo mensal, marca Estado indisponível após 240 segundos, preserva a etapa/dívidas, recebe novo registro do Estado e retoma sem repetição. Após a compensação estadual, os dois Estados concluem duravelmente a distribuição RPC e cada um registra exatamente dez confirmações municipais (20 no total); a Federação finaliza o mesmo ciclo.

## 7. Ciclo automático real (300 segundos)

```sh
if make integration-timer-300s; then
  echo 'CICLO 300s: SUCESSO'
else
  rc=$?
  echo "CICLO 300s: FALHOU (codigo $rc)"
fi
```

Critério: sem comando manual `settle`, um ciclo começa pelo temporizador real de 300 segundos; os dois Estados confirmam a compensação e, em etapa independente, concluem duravelmente dez confirmações municipais cada.

## 8. Homologação integral da Revisão 2.7.8

```sh
bash tests/validar_homologacao_completa_wsl.sh
```

O wrapper executa build limpo, testes unitários, integração ONC RPC/TCP, ensaio 240s, ciclo 300s, Clang Static Analyzer, GCC `-fanalyzer` e verificação de processos residuais. Os cenários `integration_local.sh`, `integration_repass_before_first_allocation.sh`, `integration_repass_after_five.sh`, `integration_repass_lost_municipal_ack.sh` e `integration_state_240s_recovery.sh` e `integration_timer_300s.sh` aguardam a conclusão durável da distribuição municipal em ambos os Estados antes de inspecionar snapshots ou contar confirmações. O ACK estadual à Federação confirma somente o recebimento da compensação e não significa que a distribuição municipal já terminou. O cenário de recuperação antes da primeira alocação também exige dez processos municipais em cada Estado e confere o ciclo e as duas cotas (`int64_t`) nos vinte arquivos. O resultado só é aprovado com código zero e mensagem `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`.

**Não reutilize evidências temporais de revisões anteriores:** a 2.7.8 corrige a corrida do oráculo de 240 segundos e acrescenta a mesma espera explícita aos ensaios de 240 e 300 segundos, antes das contagens municipais. Os ensaios reais de 240/300 segundos continuam sendo exigidos para esta versão. Não reduza os tempos nem simule o relógio.
