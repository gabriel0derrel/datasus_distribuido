# Auditoria requisito por requisito — Revisão 2.7.2

**Base de comparação:** `especificacao_trabalho_claudio(2).pdf`, 26 páginas.

**Escopo:** auditoria do código da Revisão 2.7.1 contra a especificação, correção das divergências identificadas e repetição dos testes locais. A Revisão 2.7.1 foi preservada.

## Correções encontradas e incorporadas

1. **Mapeamento dos IDs globais:** o código inferia o Estado e o índice local por divisão/resto por dez. A especificação exige associação dos dez IDs globais por configuração. A tabela `include/common/municipality_config.h` passou a ser a fonte única; Federação, Estado, Município e RPC resolvem a propriedade/posição por busca. A tabela é validada para unicidade e IDs de 13 bits. Os leitores de snapshots antigos convertem o índice legado para o ID configurado.
2. **Confirmação estadual independente:** o Estado esperava a conclusão da distribuição e dos ACKs municipais antes de confirmar a compensação à Federação. A especificação separa as duas confirmações. Agora o Estado persiste o plano contábil e confirma o recebimento à Federação; a distribuição municipal prossegue em etapa independente, com máscaras persistidas e retomada após falha.
3. **Deadline global de 240 segundos:** as leituras TCP podiam aguardar o timeout individual de cada socket e reiniciar a espera em leituras parciais. Foi introduzido `recv_frame_timeout`, que usa um prazo monotônico absoluto para o quadro inteiro, e conexão TCP com timeout. A Federação calcula o tempo restante do deadline do ciclo antes de cada conexão/leitura.
4. **Cadência de 300 segundos:** o agendamento era recalculado a partir do fim da tentativa anterior, podendo acumular o tempo de processamento. Agora avança a partir do prazo anterior, preservando a cadência inicial.

## Testes locais executados

- Compilação C11 estrita com `-Wall -Wextra -Wpedantic -Werror`.
- Oito testes unitários, incluindo os novos testes de mapeamento, timeout absoluto e ACK estadual independente.
- `integration_federation_protocol.py` e `integration_federation_deadline_recovery.py`.
- `check_integration_oracles.py` e `test_helpers_unit.sh`.
- Compilação e execução dos testes com AddressSanitizer e UndefinedBehaviorSanitizer.
- Clang Static Analyzer nos fontes C centrais.
- GCC `-fanalyzer` nos fontes C centrais.
- Sintaxe dos scripts shell e compilação sintática dos scripts Python.

## Limitação da homologação

Esta estação não possui `rpcbind` nem `rpcinfo`. Portanto, não foi possível executar os cenários ONC RPC ponta a ponta, o ensaio real de 240 segundos nem o ciclo automático real de 300 segundos. A implementação está alinhada estruturalmente com os requisitos inspecionados e os testes locais passaram, mas a homologação operacional da Revisão 2.7.2 permanece pendente até a execução de `bash tests/validar_homologacao_completa_wsl.sh` no WSL, com código zero e a mensagem `RESULTADO FINAL DA HOMOLOGACAO: APROVADO`.
