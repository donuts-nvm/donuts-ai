# Testes e experimentos existentes

## Inventário

| ID | Local | Objetivo | Estado |
|---|---|---|---|
| T-NVM | `testing/test_nvm.py` | latência NVM, filas e placement | suite existente |
| T-EPOCH | `testing/test_epoch.py` | domínios, schemes, hooks e timeout | suite existente |
| T-COMMIT | `testing/test_commit.py` | state, writes, collection, persist e thresholds | suite existente |
| T-REPL | `testing/test_replacement.py` | victim dirty-aware e baseline | suite existente |
| T-WATCHDOG | `testing/test_watchdog.py` | limites tempo/instruções | suite existente |
| T-CRASH | `testing/test_crash_consistency.py` | seleção none/donuts | suite existente |
| T-EPOCH-UNIT | `testing/epoch/versioned_domain_test.cc` | operações e concorrência | unidade |
| T-COMMIT-H | `testing/commit/commit_harness.cc` | caches, shadow NVM e commits | integração |
| T-REPL-H | `testing/replacement/replacement_harness.cc` | oráculos e política original | integração |
| T-LRUR-COPY | `docs/donuts/evidencias/lrur_logica_extraida.cc` | reproduzir D1/D2 | cópia histórica |

## Evidência disponível

### Epoch

`test_epoch.py` cobre mecanismos none/donuts, domínios, schemes concorrentes, hooks, timeout, dependências e configurações inválidas. É reutilizável para época, mas não para recovery.

### Commit

`test_commit.py` verifica transições MSI/MESI/MESIF, coleção L1/L2, contadores por set/LLC, thresholds, writes e persisted epoch. É evidência direta do 9.0 atual. Não prova logging ou crash recovery.

### Replacement

`test_replacement.py` compara victims com a política original, oráculo dirty-aware e estados extremos. Reutilizável diretamente.

### NVM

`test_nvm.py` verifica latências, filas, tecnologias e organizações com replay determinístico. Reutilizável para temporização, não para crash consistency.

## Evidências históricas

Resultados, CSV e XLSX dos forks não são diretamente válidos sem binário, carga, config, commit e modelo do experimento. O bug D1 foi reproduzido em uma cópia da lógica com 10.598 remoções sujas em 10^6 acessos aleatórios: evidência histórica, não replay do Sniper.

## Validade

- Reutilizável diretamente: suites epoch/commit/replacement/NVM do 9.0 atual.
- Evidência histórica: resultados 7.4/8.1, CSV e logs dos forks.
- Parcial: scripts de LoR/LoW sem integração atual.
- Revalidar: toda afirmação de recovery/persistence.
- Insuficiente: Snapshot, compile, execução sem erro ou apenas presença de classe.

## Lacunas

Não há teste dedicado para: LoR, LoW, log-before-data, pointer, recovery parcial, repeated recovery, região circular, metadata/checksum, contexto, I/O e multi-core pause.

## Plano futuro

Cada execução deve ser motivada por uma dúvida verificável:

1. unit epoch/domain;
2. unit FIFO do log;
3. LoR/LoW com shadow state;
4. falha em estados parciais;
5. persisted EID;
6. recovery newest→oldest;
7. baseline replay com mecanismo disabled;
8. performance apenas após correctness.
