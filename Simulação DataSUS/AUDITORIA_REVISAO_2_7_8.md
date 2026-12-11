# Auditoria — Revisão 2.7.8

## Escopo da alteração

A Revisão 2.7.8 corrige exclusivamente a sincronização de `tests/integration_state_240s_recovery.sh` e fortalece `tests/check_integration_oracles.py`. Nenhum fonte C de produção (`federacao/`, `estado/`, `municipio/` ou `common/`) foi alterado. Nenhuma exigência funcional ou contagem foi removida.

## Diagnóstico baseado na execução WSL da Revisão 2.7.7

O log de homologação reportou:

```text
ERRO: Estado 0 não concluiu exatamente dez confirmações municipais.
make: *** [Makefile:159: integration-temporal] Error 1
```

Entretanto, os arquivos preservados da mesma execução foram submetidos a `tests/validar_evidencia_temporal_240s.py`, que retornou `EVIDENCIA_240S: APROVADA`. O verificador conferiu sete hashes, 240 segundos exatos entre timestamps, uma transição de inatividade, retorno e retomada do mesmo ciclo, cortes estaduais persistidos uma única vez, dez cotas RPC no Estado 1, 10/10 confirmações nos dois Estados, conclusão durável nos dois Estados e finalização da Federação. Os logs completos também mostram explicitamente as confirmações dos Municípios 0–9 e 10–19.

A causa é a ordem das verificações no script. Ele aguardava a mensagem `finalizado.` da Federação e contava imediatamente as confirmações municipais. A Federação finaliza sua etapa estadual quando os Estados confirmam o recebimento/persistência das compensações. A distribuição por RPC aos dez Municípios continua no processo de cada Estado e é uma etapa independente. Assim, o script podia contar os logs antes que as confirmações fossem gravadas, embora elas ocorressem logo depois; a limpeza preservava os logs já completos.

## Correção aplicada

Depois de aguardar o encerramento do ciclo na Federação, o ensaio temporal de 240 segundos executa duas barreiras adicionais:

1. Aguarda `Estado concluiu duravelmente o ciclo de repasse` no log do Estado 0.
2. Aguarda a mesma conclusão durável no log do Estado 1.

Só depois disso continua com as contagens exatas de dez confirmações por Estado e as verificações de persistência única dos dois cortes. A mesma separação entre ACK estadual e conclusão municipal também foi explicitada no ensaio de temporizador automático de 300 segundos: ele aguarda as duas conclusões duráveis antes de contar as vinte confirmações. O guard estático exige as quatro esperas e verifica que aparecem antes das contagens. Os prazos reais de 240/300 segundos, a recuperação, a retomada e todas as confirmações continuam sendo critérios obrigatórios.

## Validação nesta revisão

A alteração é limitada a scripts shell/Python e documentação; nenhum fonte C de produção foi modificado. Nesta estação foram executados com sucesso:

- build limpo e compilação C11 estrita com `-Wall -Wextra -Wpedantic -Werror`, incluindo os binários principais e os testes RPC;
- os nove executáveis de testes unitários (`make test`);
- `check_integration_oracles.py`, agora verificando as quatro barreiras dos dois ensaios temporais;
- `check_csv_fixtures.py` (20 arquivos e 60 solicitações sintéticas válidas);
- `test_helpers_unit.sh`;
- `integration_federation_protocol.py` e `integration_federation_deadline_recovery.py`;
- compilação sintática de todos os testes Python e verificação `bash -n`/`sh -n` dos scripts.

Este ambiente de construção não possui `rpcinfo`/`rpcbind`; portanto, não é possível declarar executada aqui a integração ONC RPC nem os ensaios de relógio real de 240 e 300 segundos.

A evidência WSL da Revisão 2.7.7 é usada somente como diagnóstico da corrida. Ela **não** substitui a execução de `make integration-temporal` e `make integration-timer-300s` na Revisão 2.7.8. A aprovação operacional desta versão exige `bash tests/validar_homologacao_completa_wsl.sh` com código zero e a mensagem `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`.

## Conclusão

A reprovação informada na 2.7.7 foi um falso negativo do oráculo temporal: o log verificou a etapa municipal antes de aguardar sua conclusão, enquanto a evidência preservada demonstra que a execução real terminou corretamente. A 2.7.8 adiciona a sincronização ausente nos dois ensaios temporais sem alterar a lógica do simulador ou relaxar critérios. Sua homologação ponta a ponta permanece condicionada a uma nova execução integral no WSL.


## Atualização posterior — homologação integral no WSL

Após a elaboração desta auditoria no ambiente de construção, a Revisão 2.7.8 foi extraída e homologada no WSL do usuário. Em 11/12/2026 às 14:59:49 (-03:00), `tests/validar_homologacao_completa_wsl.sh` terminou com código de saída zero e imprimiu `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`. O log consolidado informado foi `evidencias/validacao/homologacao-completa-wsl-20261211T174717Z.log`. O wrapper executa, em sequência, validação rápida, ensaio real de 240 segundos, temporizador real de 300 segundos, Clang Static Analyzer, GCC `-fanalyzer` e verificação de processos residuais; qualquer falha interrompe a sequência antes da mensagem final de aprovação.

Esta atualização registra o resultado posterior sem alterar fontes C, scripts de teste ou critérios de aprovação. O ZIP desta reemissão difere do pacote homologado somente na documentação de conformidade/auditoria e no registro desta execução; o conteúdo executável e os testes permanecem idênticos. O arquivo completo de evidências WSL foi gerado separadamente pelo usuário como `evidencias-homologacao-2_7_8-20261211T150023.tar.gz`.


## Verificação independente do pacote FINAL — 11/12/2026

Foi feita uma segunda verificação diretamente sobre o conteúdo extraído de `Simulacro_DATASUS_Revisao2_7_8_FINAL.zip`:

- SHA-256 externo do ZIP conferido e arquivo validado por `unzip -t`.
- Os 145 arquivos listados em `MANIFEST_SHA256.txt` passaram na conferência individual; o próprio manifesto é o 146º arquivo do pacote e não lista a si mesmo.
- Comparação com o pacote-base 2.7.8: a reemissão acrescenta o registro da homologação e atualiza somente documentação/auditoria e o manifesto. Os 55 arquivos C, cabeçalhos, scripts de teste e Makefile comparados permaneceram byte a byte idênticos; não houve alteração executável após a homologação WSL.
- Build limpo C11 estrito com `-Wall -Wextra -Wpedantic -Werror`: aprovado.
- Os nove executáveis de testes unitários (`make test`): aprovados.
- Oráculos de integração (13 roteiros), fixtures CSV (20 arquivos/60 solicitações) e helpers: aprovados.
- Sintaxe de Python e dos scripts shell: aprovada.
- Integrações TCP da Federação: protocolo de dois Estados e recuperação de prazo/novo registro: aprovadas.
- Clang Static Analyzer e GCC `-fanalyzer`: oito fontes C analisados sem diagnósticos.

Limite desta segunda execução: este ambiente de empacotamento não contém `rpcinfo`/`rpcbind`; portanto, as integrações ONC RPC e os temporizadores reais de 240/300 segundos não foram repetidos aqui. Esses cenários já constam como aprovados no registro da homologação integral WSL de 11/12/2026 às 14:59:49 (-03:00), executada sobre o mesmo código e os mesmos testes. A reemissão FINAL não alterou nenhum arquivo de código ou teste; atualizou apenas a documentação e o manifesto.

A matriz `CONFORMIDADE_ESPECIFICACAO.md` foi alinhada ao resultado WSL: as células que anteriormente indicavam RPC/temporizadores pendentes agora identificam explicitamente a aprovação desses ensaios na homologação integral.
