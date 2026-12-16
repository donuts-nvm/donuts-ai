# Arquitetura independente proposta

## Requisitos obrigatórios

- transparência ao software;
- epochs globais;
- LLC dirty-aware preservando blocos até commit;
- persistência assíncrona;
- undo log before old value is replaced;
- persisted epoch pointer;
- recovery to the last complete epoch;
- caches/buffers volatile;
- no battery/software participation.

## Pendências do autor

- metadados exatos do log;
- atualização atômica do pointer;
- primeira modificação LoR;
- ondas LoW;
- um/dois row buffers;
- contexto;
- I/O barriers;
- tamanho/número de regiões;
- threshold do predictor.

## Camadas

1. **Epoch:** EpochManager/EpochCntlr/VersionedDomain, já existentes em parte.
2. **Cache/Commit:** replacement dirty-aware, trigger, coleta privada e commit engine.
3. **Persistence:** FIFO epoch-aware, canal/queue/célula separadas, persisted tracker.
4. **PIM/Log:** allocator, row buffer, bank region, command model e metadata.
5. **Logging:** interfaces LoR e LoW independentemente configuráveis.
6. **Predictor:** region, ratio, cache associativa e update no commit.
7. **Recovery:** pointer, log regions, undo procedure e context restore.

## Estados propostos

`NORMAL`, `COMMIT_REQUESTED`, `COLLECTING_PRIVATE_CACHE`, `COMMITTING_LLCCLEAN`, `LOG_FLUSH_PENDING`, `DATA_PERSISTING`, `EPOCH_PERSISTED`, `RECOVERING`, `RECOVERED`. São proposta diagnóstica, não estados presentes na beta.

## Invariantes

- I1: nenhum dirty block sai da LLC no meio da epoch;
- I2: após commit, nenhum dirty block da epoch permanece na LLC;
- I3: todo bloco modificado tem undo value;
- I4: undo record é persistido nas células antes do valor novo;
- I5: pointer avança somente após epoch completa;
- I6: recovery usa registros posteriores ao pointer;
- I7: recovery aplica newest→oldest;
- I8: repeated recovery yields the same state;
- I9: contadores sujos correspondem aos estados reais;
- I10: epochs são globalmente coordenadas.

## Cenários de falha

- antes do commit;
- durante coleta;
- após commit, antes de writes;
- antes/depois do log;
- antes/depois do data;
- partial/complete data;
- pointer before/after complete;
- recuperação interrompida;
- endereço em epochs diferentes;
- concorrência;
- write queue misturando epochs.

## Abordagens descartadas

- declarar `LogRowBuffer` persistente por ter um map;
- transferir valor antigo pelo processador;
- coalescer epochs diferentes;
- usar tempo como evidência de crash consistency;
- inferir recovery de execução bem-sucedida;
- portar headers `.refs/donuts` diretamente.

## Ordem

1. shadow state/injeção;
2. log unit tests;
3. log-before-data assertions;
4. persisted pointer;
5. recovery;
6. LoR;
7. LoW;
8. predictor;
9. context/I/O/multi-core;
10. performance.
