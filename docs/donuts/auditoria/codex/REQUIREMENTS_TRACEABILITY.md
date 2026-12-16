# Matriz de requisitos e rastreabilidade

Estados: **P** parcial; **I** implementado/modelado; **N** não implementado; **NV** não validado nesta auditoria; **A** aberto na fonte; **R** risco conhecido. “Implementado” aqui descreve código, não garantia científica.

| ID / requisito | Origem | Implementação observada | Estado | Evidência/teste existente | Problema/lacuna | Trabalho |
|---|---|---|---|---|---|---|
| REQ-EPOCH-01 epochs e EID global | tese `subsec:DonutsDinamicas`, multi-core | `EpochManager`/`EpochCntlr`, domínio único DONUTS | I/NV | `epoch_manager.*`, `epoch_cntlr.*`, T-EPOCH | EID ainda não é recovery pointer | A-01,A-02 |
| REQ-CACHE-01 reter dirty lines e solicitar commit | tese `subsec:DonutsLRUR` | `DirtyAwareCacheSet` e política factory | I/NV | `dirty_aware_cache_set.cc`; T-REPL | não cobre writeback diretório como logging-safe | A-03 |
| REQ-COMMIT-01 commit em limiar e watchdog | tese `subsec:DonutsCondicoes` | set threshold, cache dirty threshold e timeout | I/NV | `commit_cntlr.cc:118-195`; T-COMMIT/T-WATCH | cutoff global multicore e custos pause não modelados | A-04,A-05 |
| REQ-COMMIT-02 obter dado mais recente e limpar LLC mantendo linha | tese `subsec:DonutsCommit` | collect private caches, `COMMIT_REQ`, estado limpo | I/NV | `commit_cntlr.cc:220-240`; T-COMMIT | sem log; crash no commit deixa subset de dados | A-04,A-06 |
| REQ-PERSIST-01 persistência assíncrona | tese `sec:DonutsPersistencia` | envio de writes e marker lógico | P/R | `commit_cntlr.cc:242-257`, T-COMMIT | marker precede conclusão na célula; queue/EID merge | A-06,A-07 |
| REQ-LOG-01 LoR registra leitura e primeira modificação herdada | tese `subsec:DonutsLoR` | não integrada no CURRENT; beta delega NVM access; histórico OLD chama log antes de preencher read buffer | N | beta `nvm_cntlr.cc:62-78`; OLD `nvm_cntlr_donuts.cc:78-92` | OLD não captura valor antigo nem o persiste | A-08 |
| REQ-LOG-02 LoW registra bloco modificado no commit/write | tese `subsec:DonutsLoW`, SBAC-PAD | não integrada no CURRENT; PUB-74/OLD têm call path de logging, sem payload undo persistido | N | SBAC-PAD; OLD `nvm_cntlr_donuts.cc:96-137`; PUB-74 `nvm_cntlr.cc:146-177,218-223` | log em memória/contabilização não é registro persistente; nenhuma prova log-before-data | A-09 |
| REQ-LOG-03 log-before-data persistente | tese `subsec:DonutsOrdem` | ausente | N/NV | nenhum teste E2E encontrado | ordering/célula e torn record indefinidos | A-07,A-08,A-09 |
| REQ-PIM-01 log gerado dentro da hierarquia NVM | tese `sec:DonutsPIM` | beta contém enum/controller scaffolding; flush sem write | N | BETA-81 `nvm_cntlr.cc:38-78` | nada demonstra tráfego/latência/energia reduzidos | A-10 |
| REQ-PRED-01 selecionar LoR/LoW por região | tese `sec:DonutsHibrida`; detalhes `AUTHOR_INPUT` | predictor beta não integrado, measurement absent | N/A | beta `epoch_predictor.cc`; prompt tese | regra/threshold/core PC ainda requer decisão | A-11 |
| REQ-REC-01 ponteiro para última epoch durável | tese `subsec:DonutsEstado` | `PersistedEID` volátil lógico apenas | N | `epoch_cntlr.cc`; nenhum pointer NVM | marcador não é durabilidade | A-07,A-12 |
| REQ-REC-02 undo das epochs posteriores ao pointer | tese `subsec:DonutsProcedimento` | ausente | N | nenhuma implementação/teste localizada | sem recovery | A-12 |
| REQ-REC-03 crash no log/dado e recovery repetido | tese `subsec:DonutsProcedimento` | ausente | N/NV | nenhum teste de falha E2E | checksum/torn e idempotência precisam modelagem | A-12,A-13 |
| REQ-MC-01 cores pausar na mesma fronteira/contexto | tese `subsec:DonutsMulticore`; alguns trechos `AUTHOR_INPUT` | epochs global, mas pause/context save absent | P/A | T-EPOCH cobre lógica de domains; não fluxo hardware | cross-core in-flight stores and registers | A-14 |
| REQ-IO-01 operação externa espera época persistida | tese `subsec:DonutsES`, trecho com `AUTHOR_INPUT` | ausente | N/A | nenhuma | requisito final depende aprovação/clareza científica | A-15 |
| REQ-MODEL-01 NVM latência/performance | tese Cap. 4/5 | modelos NVM e write queue | I/NV | `common/performance_model/nvm`; T-NVM | sem banks/row hit/PIM; stats precisam distinção | A-16 |
| REQ-BASE-01 mecanismo none mantém baseline | arquitetura do projeto/CLAUDE | config default `none`; checks | I/NV | `mechanism_type.cc`, T-MECH | replay exato não executado aqui | A-01 |
| REQ-METRIC-01 separar custo de canal/célula/PIM | tese `subsec:DonutsCusto` e research objective | stats atuais incompletas para log/PIM | N | stats & configs inspecionados | “PIM elimina custo” não provado | A-16 |

## Identificadores de problemas relacionados

- `HIST-01..15`: análise em [HISTORICAL_ANALYSIS.md](HISTORICAL_ANALYSIS.md).
- `T-NVM`, `T-EPOCH`, `T-WATCH`, `T-COMMIT`, `T-REPL`, `T-MECH`, `T-STATS`: inventário em [TESTING_AND_LESSONS.md](TESTING_AND_LESSONS.md).
- `INV-01..11`: invariantes em [CLEAN_REIMPLEMENTATION.md](CLEAN_REIMPLEMENTATION.md).
- `A-01..A-17`: tarefas e critérios em [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md).

Nenhum percentual de conclusão é apresentado: os requisitos têm dependências e importância distintas, e não há uma ponderação aprovada nem demonstração integrada que permita soma objetiva.

