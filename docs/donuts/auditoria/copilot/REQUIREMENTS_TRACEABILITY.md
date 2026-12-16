# Rastreabilidade de requisitos

## Identificadores

- `REQ-DONUTS-*`: requisitos científicos;
- `REQ-CC-*`: consistência;
- `IMP-*`: implementação;
- `TEST-*`: teste;
- `PROB-*`: problema;
- `ACT-*`: atividade em `DEVELOPMENT_PLAN.md`.

| Requisito | Origem | Implementação | Estado | Evidência | Problema | Trabalho |
|---|---|---|---|---|---|---|
| REQ-DONUTS-01 epochs por ocupação dirty | tese §Módulo 1 | CommitCntlr set/cache | Implementado parcial | commit_cntlr.cc; test_commit.py | recovery absent | ACT-01/11 |
| REQ-DONUTS-02 dirty blocks retained | tese §LRU-R | DirtyAwareCacheSet | Implementado/testado | replacement_harness.cc | D1/D2 corrigidos | ACT-01 |
| REQ-DONUTS-03 commit não invalida | tese §Commit | COMMIT_REQ M→clean | Implementado/testado | test_commit.py | cells não comprovadas | ACT-02 |
| REQ-DONUTS-04 persistência assíncrona | tese §Persistência | PERSIST_REQ | Implementado parcial | commit_cntlr.cc | sem log/pointer | ACT-02 |
| REQ-DONUTS-05 LoR | tese §LoR | não integrado 9.0 | Não implementado | forks históricos | D5/D7 | ACT-05 |
| REQ-DONUTS-06 LoW | tese §LoW | protótipo 7.4/old | Histórico parcial | fork files | não integrado 9.0 | ACT-06 |
| REQ-DONUTS-07 log-before-data | tese §Ordem | sem prova E2E | Não validado | none | shadow state | ACT-03/04/06 |
| REQ-DONUTS-08 log via PIM | tese §PIM | esqueleto beta | Não implementado | NVM cntlr beta | flush não persiste | ACT-04 |
| REQ-DONUTS-09 predictor híbrido | tese §Módulo 5 | epoch predictor beta | Esboço | epoch_predictor.cc | desconectado | ACT-08 |
| REQ-DONUTS-10 regiões circulares | tese §Regiões | absent | Não implementado | none | AUTHOR_INPUT | ACT-04 |
| REQ-DONUTS-11 pointer persisted epoch | tese §Estado | EpochCntlr persisted counter | Não persistente | epoch_cntlr.cc | no NVM pointer | ACT-09 |
| REQ-DONUTS-12 recovery undo | tese §Recuperação | absent | Não implementado | none | none | ACT-10 |
| REQ-DONUTS-13 contexto | tese §Contexto | Snapshot only | Não implementado | fork snapshot | instrumentação | ACT-11 |
| REQ-DONUTS-14 epoch global | tese §Multi-core | EpochManager domains | Infraestrutura | test_epoch.py | pause absent | ACT-12 |
| REQ-DONUTS-15 I/O barrier | tese §I/O | absent | Não implementado | none | AUTHOR_INPUT | ACT-13 |
| REQ-CC-01 dirty lost | garantia tese | harness counters | Implementado parcial/testado | test_commit.py | recovery absent | ACT-01 |
| REQ-CC-02 old value protected | undo logging | absent | Não validado | none | shadow state | ACT-03/05/06 |
| REQ-CC-03 partial persistence recoverable | failure model | absent | Não validado | none | shadow state | ACT-10 |
| REQ-CC-04 repeated recovery | tese | absent | Não validado | none | none | ACT-10 |
| REQ-PERF-01 NVM model | tese §Implementação | perf_model/nvm | Implementado/testado | test_nvm.py | banks incomplete | ACT-14 |
| REQ-PERF-02 async persist | tese §Persistência | PERSIST_REQ | Implementado parcial | test_commit.py | pause not modeled | ACT-02/14 |
| REQ-PERF-03 menos writes de log | LoR/LoW/predictor | absent/predictor | Não validado | none | hybrid rule open | ACT-05/06/08 |
| REQ-PERF-04 menos tráfego canal | PIM | absent | Não demonstrado | none | cannot label as elimination | ACT-04 |

## Problemas

| ID | Situação |
|---|---|
| PROB-P01 D1/D2 | corrigido no 9.0 |
| PROB-P02 D3 | não corrigido em histórico |
| PROB-P03 D5/D6/D7 | presentes na beta 8.1, não portar |
| PROB-P04 timeout sem dirty | verificar epoch sem writes |
| PROB-P05 log buffer beta | flush limpa sem persistir |
| PROB-P06 coalescing histórico | combina por endereço |
| PROB-P07 recovery test gap | nenhum teste E2E |

## Testes

| ID | Cobertura | Estado |
|---|---|---|
| TEST-EPOCH | epochs/domains/hooks | existe |
| TEST-COMMIT | LLC commit/persist tracking | existe |
| TEST-NVM | timing/organizations | existe |
| TEST-REPL | dirty-aware policies | existe |
| TEST-LRUR-HIST | D1/D2 copy | histórico |
| TEST-LOR | LoR first modification | ausente |
| TEST-LOW | LoW order | ausente |
| TEST-RECOVERY | crash/undo | ausente |
| TEST-CONTEXT | save/restore | ausente |
| TEST-MULTICORE | global epoch | ausente |
| TEST-IO | barrier/persist | ausente |

As atividades ACT-01..ACT-14 são detalhadas em `DEVELOPMENT_PLAN.md`.
