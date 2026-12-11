> Documento histórico da Revisão 2.1. Para o estado da distribuição atual, consulte `AUDITORIA_REVISAO_2_3.md`.

# Auditoria independente — pacote Revisão 2.1

Data: 11/12/2026 (UTC)

## Conclusão

**Não há base para declarar conformidade integral nem ausência absoluta de erros.** A Revisão 2.1 é uma repacotagem da Revisão 2 com correções dos caminhos dos guias de execução. O código funcional é o mesmo da Revisão 2; esta atualização não deve ser confundida com uma nova implementação ou homologação.

## Verificações repetidas a partir do ZIP anexado

- Integridade do ZIP (`unzip -t`): aprovada.
- Manifesto SHA-256 interno: todos os arquivos listados conferiram.
- Extração limpa em diretório temporário: aprovada.
- Compilação estrita C11 (`-Wall -Wextra -Wpedantic -Werror`): aprovada.
- Cinco testes unitários: aprovados.
- Teste TCP Estado–Federação com dois Estados simulados: aprovado.

## Bloqueio observado

A execução de `make integration` parou no pré-requisito de RPC: o ambiente de auditoria não contém `rpcinfo` nem `rpcbind`. Portanto, não foram executados nesta estação os cenários ONC RPC ponta a ponta. Não é válido converter a compilação dos testes RPC em afirmação de que os testes de servidor/cliente reais passaram.

## Requisitos que continuam sem homologação integral

1. Execução de integração ONC RPC no Ubuntu/WSL, com `rpcbind` ativo.
2. Ensaio real cronometrado do ciclo automático de 300 segundos.
3. Ensaio real cronometrado do prazo de indisponibilidade/retorno de 240 segundos e recuperação a partir da etapa persistida.
4. Exercício com fixtures controladas das migrações dos snapshots estaduais e do diário da Federação. A migração municipal v3→v6 tem teste unitário, mas isso não prova as migrações dos outros níveis.
5. A Federação conserva o ciclo pendente quando um relatório ausente impede conferir o conjunto completo de dívidas. Não faz liquidação parcial que dependa de dados de Estado ausente. É necessário comparar esse comportamento com o cenário exigido no enunciado e comprovar retomada com o Estado retornando.

## Erros documentais corrigidos nesta distribuição

- `execucao.md` apontava para `simulacro-datasus-revisao1`, que não é a pasta desta revisão.
- `ROTEIRO_APRESENTACAO_WINDOWS.md` indicava nome de pasta de extração/cópia diferente do diretório interno do ZIP.

## Procedimento de homologação no WSL

Na pasta extraída `simulacro-datasus-revisao2_1`:

```sh
sudo apt update
sudo apt install build-essential gcc make clang pkg-config libtirpc-dev \
  rpcbind rpcsvc-proto python3 iproute2 procps
sudo service rpcbind start
rpcinfo -p 127.0.0.1
sha256sum -c MANIFEST_SHA256.txt
bash tests/validar_wsl.sh
```

O critério é o término com `RESULTADO: SUCESSO` e log íntegro em `evidencias/validacao/`. Em seguida, execute separadamente os ensaios de 240 e 300 segundos descritos no `PLANO_DE_TESTES.md`, preservando os logs.

## Observação sobre garantia de qualidade

Mesmo uma suíte integral aprovada não demonstra matematicamente ausência de todos os defeitos. Ela fornece evidência de que os cenários testados passaram. Qualquer falha ou requisito não exercitado deve permanecer declarado.
