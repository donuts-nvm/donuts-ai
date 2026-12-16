# Engenharia reversa da implementação beta e portagem

## Base do Sniper

A implementação atual usa CMake/C++23 e integra-se em:

- núcleo → cache L1/L2/LLC;
- LLC → diretório MSI em `common/core/memory_subsystem/parametric_dram_directory_msi/`;
- diretório → controlador DRAM/NVM em `common/core/memory_subsystem/pr_l1_pr_l2_dram_directory_msi/`;
- modelo de tempo em `common/performance_model/nvm/`;
- política em `common/crash_consistency/donuts/cache/replacement_policy/`.

Todo diretório sob `common/` é include path; headers do projeto devem ter nomes únicos.

## H-01: infraestrutura de épocas

Arquivos: `epoch_cntlr.{h,cc}`, `epoch_manager.{h,cc}`, `versioned_domain.{h,cc}`, `watchdog.{h,cc}` e hooks.

O Sniper original não fornece epochs. O 9.0 atual mantém EID, persisted EID, domínios, dependências e watchdog. Fluxo: timeout/commit solicita `HOOK_EPOCH_END`, atualiza SystemEID/watchdog, emite `HOOK_EPOCH_COMMITTED`, anuncia persistência e começa `HOOK_EPOCH_START`.

Estado: implementada e coberta por `testing/test_epoch.py`. Falta associar esta infraestrutura a uma recuperação persistente completa.

## H-02: política dirty-aware

Arquivos: `dirty_aware_cache_set.cc`, `dirty_aware_lru.cc` e variantes, `dirty_aware_set_factory.{h,cc}`.

Sem via livre, a base não devolve uma vítima dirty; a LRU-R escolhe apenas candidatos limpos. O conjunto trava e o contador é atualizado por `trackState()`.

Estado: implementada com testes extensivos. Corrige D1/D2 históricos da busca de vítima da LRU-R.

## H-03: commit da LLC

Arquivos: `commit_cntlr.{h,cc}`, diretório MSI e `shmem_msg.{h,cc}`.

Disparo: limiar do conjunto, limiar global da LLC e timeout por tempo/instruções.

Fluxo:

1. `prepareInsertion()` detecta o conjunto e trava todos os sets em ordem.
2. `EpochCntlr.commit()` chama `HOOK_EPOCH_END` e inicia a epoch seguinte.
3. `writeBlocks()` percorre sets e coleta cópias privadas.
4. Cada bloco MODIFIED passa para estado limpo e gera `COMMIT_REQ`.
5. O diretório grava na NVM e envia `PERSIST_REQ`.
6. O controlador anuncia a epoch persistida ao recebê-lo.

Estado: implementada e coberta por `testing/test_commit.py`. Não há recovery nem log. Limites: no pause dos núcleos, nenhum contexto, PERSIST_REQ não prova gravação das células e a write queue pode misturar epochs.

## H-04: modelos de NVM

Arquivos: `common/performance_model/nvm/`, `nvm_write_queue.*` e `config/memory_organizations/`.

Estado: implementada e coberta por `testing/test_nvm.py` em latência, filas e placement. Não é, por si só, implementação de logging.

## H-05: logging

Na beta a749219:

- `LogPolicy` oferece disabled/LoR/LoW/hybrid/cmd;
- `LogRowBuffer::flush()` limpa o mapa sem escrever na região de log;
- `EpochPredictor` executa testes no construtor e tem dependências desconectadas;
- `NvmCntlr` registra um enum por reinterpret_cast, defeito conhecido;
- `NvmCntlr.getDataFromNvm()` e `putDataToNvm()` não criam registros operacionais.

Nos forks 7.4/old, LoR/LoW existem em chamadas de leitura/escrita e o row buffer acumula tamanho. Não há metadados completos nem recuperação end-to-end comprovada.

Estado: parcialmente implementada em forks históricos, não integrada ao 9.0 atual.

## H-06: recuperação

Não há ponteiro persistente, undo, torn/checksum ou restauração de contexto encontrados no 9.0 atual. `Snapshot` é instrumentação, não checkpoint.

Estado: não implementada.

## Reconstrução independente

1. conservar epoch/commit testados;
2. redesignar uma interface explícita de log;
3. implementar LoR/LoW no controlador;
4. separar canal, row buffer de log e gravação nas células;
5. persistir metadados;
6. implementar ponteiro e recuperação;
7. portar preditor após medição real;
8. incluir multi-core e I/O sem perder correção.
