# Simulacro DATASUS — Revisão 2.7.8

Implementação em C/POSIX do simulacro distribuído especificado para três níveis: Federação, Estado e Município. A Revisão 2.7.8 mantém os fontes C de produção das revisões anteriores e corrige a sincronização dos ensaios temporais de 240 e 300 segundos: após a Federação finalizar a compensação estadual, os testes aguardam a conclusão municipal durável independente dos dois Estados antes de contar as confirmações RPC. As verificações de dez confirmações por Estado permanecem obrigatórias.

> **Situação:** implementação revisada e testes executáveis nesta estação aprovados. A homologação de ONC RPC real e dos tempos reais de 240 e 300 segundos ainda depende da execução no WSL com `rpcbind` ativo. Não se declara homologação ponta a ponta antes dessa etapa.

## Estrutura

```text
federacao/    processo e lógica da Federação
estado/       processo do Estado e criação dos dez processos municipais
municipio/    lógica dos processos municipais
common/       protocolo TCP, RPC/XDR, CRC32, persistência e regras de domínio
include/      interfaces e estruturas compartilhadas
data/         persistência binária de execução
usuarios/     20 massas CSV sintéticas, uma por Município global 0 a 19
tests/        testes unitários, integrações e verificadores
Makefile      compilação e alvos de validação
execucao.md   instalação, execução e demonstração
```

Os diretórios `include/`, `tests/` e `evidencias/` são auxiliares; todos os diretórios funcionais exigidos no item 6 da especificação estão presentes.

## Requisitos implementados

- IDs de usuário `uint64_t` no formato `[46 bits pessoa | 5 bits Estado | 13 bits Município global]`, com extração bitwise e mapeamento global de Municípios validado por configuração em `include/common/municipality_config.h`.
- Até 32 Estados e dez processos municipais por Estado, criados por `fork()`. Os códigos de serviço são 0 (consulta) e 1 (vacina).
- RPC/TI-RPC entre Município e Estado e TCP entre Estado e Federação. Os contratos XDR e os quadros de comunicação carregam CRC32, validado pelo receptor.
- Estruturas exigidas da Federação e do Estado: vetores fixos com dimensões especificadas, pilhas dinâmicas para coleções variáveis, FIFO persistente, histórico indexado independente, vetores de controle e máscaras de confirmação.
- Compensação municipal em duas passagens no Estado: primeiro valida a igualdade contábil; depois recalcula e envia cada cota imediatamente, sem tabela intermediária com as dez cotas.
- Todas as solicitações, inclusive atendimento do próprio Município, têm ID transacional de 32 bits (`13 bits Município global + 19 bits sequência persistente`), reserva, registro, resposta pendente, consulta de situação e confirmação definitiva. Atendimento próprio não cria dívida intraestadual artificial.
- Cotas-base estaduais de 500 e municipais de 50 por serviço, com obrigações negativas preservadas para ciclos futuros e saldos não utilizados desconsiderados.
- Reservas preservadas através da virada mensal: `disponível = nova_cota_livre + reservado`. Uma confirmação consome a unidade comprometida. Uma rejeição no mesmo ciclo libera somente a reserva; se a reserva veio da competência anterior, a unidade antiga é descartada ao liberar a reserva, sem aumentar a cota livre do novo ciclo.
- Snapshot municipal versão 8 marca, em cada item pendente, se sua reserva atravessou o repasse; a migração do snapshot v7 classifica conservadoramente as pendências existentes como herdadas quando já havia ciclo de repasse registrado.
- Ciclo automático de 300 segundos e prazo persistido de 240 segundos para retorno de Estado indisponível. A retomada usa a fase persistida.
- Persistência binária de Federação, Estado, transações e cada Município por ID global.

A matriz com a correspondência dos requisitos está em `CONFORMIDADE_ESPECIFICACAO.md`; o relatório consolidado desta versão é `AUDITORIA_REVISAO_2_7_8.md`. Os arquivos `AUDITORIA_REVISAO_2_*.md` de versões anteriores são registros históricos, não relatórios da versão atual.

## Build e testes locais

```sh
make clean
make -j"$(nproc)" all test build/test_rpc_bad_crc \
  build/test_rpc_idempotency build/seed_expired_federation \
  CFLAGS='-std=c11 -O2 -g -Wall -Wextra -Wpedantic -Werror -MMD -MP'
python3 tests/integration_federation_protocol.py
python3 tests/integration_federation_deadline_recovery.py
python3 tests/check_integration_oracles.py
python3 tests/check_csv_fixtures.py
sh tests/test_helpers_unit.sh
```

A validação acima cobre compilação estrita, nove testes unitários, integração TCP multiestado, recuperação do prazo em teste controlado, consistência dos roteiros e 20 massas CSV (60 solicitações sintéticas). Ela **não substitui** a integração ONC RPC real nem os ensaios com relógio real.

## Homologação operacional no WSL

Dependências:

```sh
sudo apt update
sudo apt install build-essential gcc make clang pkg-config \
  libtirpc-dev rpcbind rpcsvc-proto python3 iproute2 procps
sudo service rpcbind start
rpcinfo -p 127.0.0.1
```

Na raiz desta versão:

```sh
bash tests/validar_homologacao_completa_wsl.sh
```

A aprovação operacional requer código de saída zero e a mensagem `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`. O wrapper executa as integrações ONC RPC/TCP, o ensaio real de 240 segundos, o ciclo automático real de 300 segundos, analisadores estáticos e conferência de processos. Não reduza os prazos nem use `settle` durante o teste automático de 300 segundos.

## Segurança e persistência

Os binários são gravados em `data/` ou no diretório indicado por `--data-dir`. Não apague arquivos `.bin` enquanto houver operações pendentes ou ciclo ativo. CRC32 detecta corrupção acidental, mas não é autenticação nem confidencialidade; o projeto não implementa TLS e não deve ser exposto à Internet.

## Documentação complementar

- `AUDITORIA_REVISAO_2_7_8.md`: auditoria consolidada desta versão e limites das evidências.
- `execucao.md`: instalação, execução manual e demonstração.
- `PLANO_DE_TESTES.md`: critérios de testes e homologação.
- `ROTEIRO_APRESENTACAO_WINDOWS.md`: preparação no Windows/WSL2 e apresentação.
- `REFERENCIAS_DO_CURSO.md`: referências acadêmicas fornecidas para o trabalho.
- `NOTAS_DE_VERSAO.md`: histórico das revisões.
