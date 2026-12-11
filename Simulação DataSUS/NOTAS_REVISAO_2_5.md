# Revisão 2.5 — resumo de mudanças

1. Removida do snapshot atual do Estado a matriz intermediária de cotas municipais calculadas. A distribuição utiliza duas passagens iterativas, com conferência contábil antes do envio e recálculo de cada Município imediatamente antes do RPC.
2. Snapshot do Estado promovido a v5, com migração explícita do formato v4 anterior e manutenção dos caminhos v1/v2/v3/legados.
3. Adicionados testes unitários com fixtures de migração para Estado v1/v2/v3/v4/legado e Federação v1/v2/v3.
4. Adicionado ensaio real de prazo 240s e retomada do Estado após indisponibilidade do coordenador.
5. Adicionado ensaio real do timer automático de 300s sem comando `settle`.
6. O guard estático agora audita treze scripts de integração e confere os critérios críticos dos dois ensaios temporizados.
7. Adicionado `tests/validar_homologacao_completa_wsl.sh`, que executa toda a bateria, ensaios temporais, Clang, GCC e limpeza final dos processos.
8. Os ensaios temporais preservam logs e hashes SHA-256.

## Status

A compilação estrita, sete testes unitários, teste TCP, helpers, guard e analisadores estáticos passaram nesta estação. A integração ONC RPC real e os ensaios temporais desta revisão precisam ser executados no WSL de entrega pelo validador único antes da homologação final.

## Correção 2.5.1 — reconexão após expiração do prazo

A primeira homologação WSL da Revisão 2.5 confirmou a transição de 240 segundos para Estado inativo, mas falhou ao comprovar o retorno do Estado reiniciado. A análise do código identificou duas causas acopladas: a Federação mantinha o deadline vencido, fazendo o laço acordar continuamente, e ainda tentava abrir uma conexão usando o endpoint antigo de um Estado já marcado inativo. Durante o reinício, essa tentativa podia bloquear o processamento do novo registro enviado pelo Estado.

A correção:

- impede a Federação de iniciar reconexões usando o endpoint antigo enquanto o Estado estiver marcado inativo;
- consome e persiste o deadline quando todos os Estados ainda pendentes já estão marcados inativos, mantendo fase, participantes, relatórios, dívidas e confirmações do ciclo;
- permite que um ciclo ativo persista com deadline zero, representando prazo já consumido;
- reativa o Estado e limpa a máscara de inatividade somente após novo registro e handshake TCP bem-sucedidos;
- se o Estado cair novamente antes de concluir a etapa, volta a ser marcado inativo imediatamente, sem receber um segundo prazo de quatro minutos;
- limita a repetição do laço a um segundo caso haja falha na persistência do consumo do prazo, sem impedir que eventos de rede acordem o processo.

O teste unitário da Federação agora cobre consumo persistente do deadline, retorno do Estado e nova queda antes da conclusão do ciclo. A homologação completa com ONC RPC real e os prazos reais de 240/300 segundos permanece obrigatória no WSL de entrega.

- Adicionado `integration_federation_deadline_recovery.py` com fixture de diário expirado e dois peers TCP simulados; o teste é executado por `make integration` e pelo alvo `make integration-deadline-recovery`, cobrindo consumo do prazo, novo registro, handshake, retomada e finalização.


## Correção 2.5.2 — integridade dos logs com processos municipais sobreviventes

A homologação WSL da 2.5.1 mostrou que o comportamento funcional chegou à finalização: o Estado 1 retornou, os dez Municípios registraram as cotas do ciclo, o coordenador apresentou confirmação cumulativa 10/10 e ambos os Estados concluíram duravelmente o ciclo. A asserção do teste falhou ao contar linhas individuais de progresso no arquivo de log.

A causa foi o descritor do arquivo de log: os Municípios sobreviventes herdaram o descritor aberto inicialmente sem `O_APPEND`; após o coordenador ser reiniciado, ele abriu o mesmo caminho em modo append, mas os filhos continuaram escrevendo pelo descritor antigo com offset compartilhado. Assim, logs dos Municípios podiam sobrescrever linhas recém-gravadas pelo coordenador, produzindo uma evidência incompleta. A revisão 2.5.2 abre o primeiro descritor em append, evita herança de buffers pendentes e exige que a mensagem de handshake seja nova.

O verificador offline pode revalidar a evidência real de 11/12/2026 já capturada, sem simular eventos ou repetir os 240 segundos. Ele não substitui o novo teste de 300 s nem a análise estática no WSL.
