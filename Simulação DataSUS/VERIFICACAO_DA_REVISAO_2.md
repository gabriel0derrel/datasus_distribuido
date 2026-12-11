> **Documento histórico da Revisão 2.** A distribuição atual é a Revisão 2.5. Consulte `AUDITORIA_REVISAO_2_5.md`, `CONFORMIDADE_ESPECIFICACAO.md` e `NOTAS_DE_VERSAO.md` para o estado atualizado.

# Verificação do pacote — Simulacro DATASUS / Revisão 2

**Data:** 11/12/2026  
**Situação:** pacote reconstruído para validação no Ubuntu/WSL. Não é uma declaração de homologação integral.

## O que foi alterado nesta revisão

A revisão foi construída sobre o ZIP Revisão 1 anexado, preservando o arquivo original. As alterações de código incluem identificador de transação `uint32_t` com 13 bits de Município global e 19 bits de sequência; migração de snapshots municipais legados; registro RPC com estado pendente e consulta de situação; persistência de histórico e ordem das operações no Estado; reserva municipal que só é consumida após resultado definitivo; CRC32 nos contratos de comunicação; vetores e agregação de dívidas municipais; cálculo de estoques e conferência contábil; controle separado de envio e confirmação; prazo de retorno de Estado de 240 segundos persistido; e ciclo automático configurado em 300 segundos.

Foi identificado e corrigido também um defeito de regra de negócio: um atendimento realizado no próprio Município do usuário era rejeitado. Agora ele pode ser processado e consumir estoque após a confirmação, sem criar dívida intraestadual artificial. Esse caminho tem teste unitário próprio e cenário ONC RPC preparado para a execução no WSL.

## Verificações executadas nesta estação

| Verificação | Resultado observado |
|---|---|
| Compilação limpa dos executáveis e testes com C11, `-Wall -Wextra -Wpedantic -Werror` | Aprovada |
| `test_model` | Aprovado |
| `test_protocol` | Aprovado |
| `test_municipality_recovery` | Aprovado |
| `test_domain` | Aprovado |
| `test_state_transactions` | Aprovado |
| Teste de protocolo TCP da Federação com dois Estados simulados, CRC, dívidas municipais, agrupamento, alocação e ACK | Aprovado |
| Clang Static Analyzer nos oito fontes C centrais | Sem diagnósticos |
| GCC `-fanalyzer` nos mesmos oito fontes | Sem diagnósticos |
| AddressSanitizer + UndefinedBehaviorSanitizer nos cinco testes unitários | Aprovados |
| Sintaxe de 13 scripts POSIX Shell (`sh -n`) e do validador Bash (`bash -n`) | Aprovada |
| Sintaxe Python do teste TCP | Aprovada |

Os logs correspondentes estão em `evidencias/validacao/`.

## Testes ainda não executados nesta estação

O ambiente de criação não possui os comandos `rpcbind` e `rpcinfo`. A tentativa de instalar `rpcbind` não foi possível porque o repositório de pacotes deste ambiente não disponibilizou o pacote. Portanto, não foram executados aqui os testes ONC RPC reais nem `make integration`. A bateria está incluída no pacote, incluindo os cenários de CRC inválido, idempotência RPC e atendimento no próprio Município.

Também não foram realizados nesta estação ensaios cronometrados com espera real de cinco minutos para o ciclo mensal ou quatro minutos para indisponibilidade, nem fixtures legadas controladas para migração do Estado e da Federação.

## Limitações funcionais conhecidas

1. Quando um Estado não envia relatório e sua ausência impede validar o conjunto de dívidas, a Federação mantém o ciclo pendente; esta revisão não faz liquidação parcial independente dos Estados ausentes.
2. O intervalo de 300 segundos e o prazo de 240 segundos estão implementados/configurados, mas os ensaios cronometrados completos ainda precisam ser feitos no WSL.
3. A fila de requisições pendentes e o histórico são persistidos no mesmo arquivo versionado de transações, regravado atomicamente como snapshot. A ordem FIFO é reconstituída pela sequência de chegada; não há um arquivo separado exclusivamente para a fila.
4. A integração ONC RPC integral e as migrações de Estado/Federação precisam ser verificadas no ambiente WSL do usuário.

Essas limitações não devem ser omitidas na apresentação nem confundidas com testes aprovados.

## Como validar no WSL

Depois de extrair o ZIP, entre na pasta `simulacro-datasus-revisao2` e execute:

```sh
sudo apt update
sudo apt install build-essential gcc make clang pkg-config libtirpc-dev \
  rpcbind rpcsvc-proto python3 iproute2 procps
sudo service rpcbind start
rpcinfo -p 127.0.0.1
sha256sum -c MANIFEST_SHA256.txt
bash tests/validar_wsl.sh
```

O critério de aprovação da suíte integrada é a conclusão de `bash tests/validar_wsl.sh` com `RESULTADO: SUCESSO`. Se algum teste falhar, preserve o log em `evidencias/validacao/` e não use o pacote como homologado.

## Integridade

`MANIFEST_SHA256.txt` lista hashes SHA-256 de todos os arquivos de projeto do pacote, exceto o próprio manifesto. O validador WSL repete essa verificação no final da execução. O SHA-256 do arquivo ZIP é fornecido em arquivo `.sha256` ao lado do pacote distribuído.


## Revalidação da evidência temporal de 240 segundos

A Revisão 2.5.2 inclui `tests/validar_evidencia_temporal_240s.py`. Para revalidar uma pasta de evidências WSL real já produzida, sem iniciar processos nem repetir a espera, execute:

```bash
make integration-temporal-evidence EVIDENCE_DIR=/caminho/para/revisao2_5-temporal-240s-AAAAMMDDTHHMMSSZ
```

O verificador confere o prazo e timestamps, inatividade e retorno do Estado, persistência dos dois cortes, cotas RPC para os dez Municípios do Estado reiniciado, marcador cumulativo 10/10, conclusão durável, finalização da Federação e SHA-256. A revalidação de logs não substitui o teste real de 300 segundos nem a suíte RPC/analisadores no WSL. O wrapper aceita a variável `DATASUS_REUTILIZAR_EVIDENCIA_240S_DIR` para reutilizar explicitamente essa evidência; sem ela executa novamente o teste real de 240 segundos.
