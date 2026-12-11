# Massas CSV sintéticas

Esta pasta contém 20 massas de teste, `municipio_0.csv` até `municipio_19.csv`, para a demonstração com os Estados 0 e 1 e a configuração global padrão (Municípios 0–9 no Estado 0 e 10–19 no Estado 1).

Cada arquivo tem o cabeçalho `user_id,service` e três solicitações sintéticas: um usuário do próprio Município (`service=0`), um usuário de outro Município do mesmo Estado (`service=1`) e um usuário de Município de outro Estado (`service=0`). Os IDs de pessoa foram gerados apenas para teste; não são dados reais nem identificam pacientes.

Os nomes dos arquivos usam o ID global do Município prestador. Os campos dos registros usam o ID de usuário completo `[46 bits pessoa | 5 bits Estado de origem | 13 bits Município global de origem]`. O campo `service` usa `0` para consulta e `1` para vacina.

Ao executar o Estado com `--csv-dir usuarios`, esses exemplos são consumidos incrementalmente. Para uma demonstração isolada, prefira criar um diretório CSV temporário, como nos passos de `execucao.md`, para não misturar a massa completa com um cenário menor.
