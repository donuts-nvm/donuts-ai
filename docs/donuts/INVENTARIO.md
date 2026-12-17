# Inventário: o que já existe, onde, em que estado

Levantado em 14/12/2026 a partir dos clones em `.refs/` (commits abaixo). Cada linha diz onde
**conferir**; este arquivo não substitui a leitura do código. Ao confirmar, corrigir ou
encontrar algo novo, atualize este arquivo no mesmo commit.

## Base deste repositório

- `HEAD 7500506e` = `snipersim/snipersim` main (Sniper 9.0), sem nenhuma alteração do DONUTS.
- Build CMake (`CMakeLists.txt`): C++23; todo `.cc` em `common/` entra pelo glob
  `CONFIGURE_DEPENDS`; **todo diretório sob `common/` é caminho de include e os headers são
  incluídos pelo nome** (`CMakeLists.txt:88-99`). Dois headers com o mesmo nome em pastas
  diferentes tornam o `#include` ambíguo. O DONUTS 8.1 tem `cache_cntlr.h`, `cache_set.h`,
  `cache_set_lru.h` e `nvm_cntlr.h` duplicados: renomeie ao portar.
- `NDEBUG` não é definido nem no Release: `assert` e `LOG_ASSERT_ERROR` estão ativos.

## Repositórios de referência

| Repositório (`.refs/<dono>__<nome>`) | Commit | Base | Uso |
|---|---|---|---|
| `kleberkruger__donuts_7.4` | e9eebe4 | Sniper 7.4 | versão dos **resultados publicados**; LRU-R, épocas, LoR/LoW no `NvmCntlr` |
| `donuts-nvm__donuts-old` | 76f98cb | pré-8.1 | LoR, LoW e *row buffer* de *log* em uso; mensagens `COMMIT`/`PERSIST`; `BACKLOG`, `DEVNOTES` |
| `donuts-nvm__donuts-hybrid` | 1a5912f | pré-8.1 | LRU-R e controlador de cache (sem preditor, apesar do nome) |
| `donuts-nvm__donuts` | a749219 (main) | 8.1 | reescrita modular em `common/crash_consistency/`; ramos `donuts`, `nvm-support` |
| `kleberkruger__snipersim` | 7ffa32b | 8.1 | ramo `feature/nvm-support`; PR aberto no upstream: snipersim/snipersim#25 "Added support for Non-Volatile Memory (NVM)" (27/11/2024) |
| `kleberkruger__snipersim_bk2/bk3` | 54d5d76 / fdd1226 | 7.x | protótipos de 2020 (checkpoint por mensagens, "KLRU") |
| `kleberkruger__PiCL`, `kleberkruger__NVOverlay` | 60c6116 / d6c07b1 | 7.x | reimplementações dos concorrentes |
| `donuts-nvm__benchmarks`, `snipersim__benchmarks` | 9ce92fa / ba6004f | — | automação (SPEC, PARSEC, SPLASH-2, NPB) |
| `kleberkruger__tese-doutorado` | 686efee | — | especificação do mecanismo (Cap. 4) e da avaliação (Cap. 5) |

A tese (`src/prompts/implementacao.md`) traz uma tabela por componente com o estado de cada
repositório. Consulte-a junto com esta.

## Componentes (estado em `donuts-nvm/donuts@a749219`, salvo indicação)

| Componente | Arquivos | Estado | Observação |
|---|---|---|---|
| Modelos de NVM (`constant`, `normal`, `readwrite`) | `common/performance_model/nvm_perf_model*` | opera | latências distintas de leitura/escrita; sem localidade de *row buffer* |
| `Project` (seleção baseline × DONUTS) | `common/crash_consistency/project.*` | opera | chave `general/project_type` |
| `EpochManager`/`EpochCntlr`/`Watchdog` | `common/crash_consistency/epoch_*`, `watchdog.*` | opera (1 domínio) | ver D4 e D9 |
| `Snapshot` | `common/crash_consistency/snapshot/` | opera | instrumentação, não é *checkpoint* |
| LRU-R | `crash_consistency/donuts/cache/replacement_policy/cache_set_lru.cc` | opera, **com defeitos D1 e D2** | demais políticas escritas, mas rejeitadas pela fábrica |
| LLC/controlador DONUTS | `crash_consistency/donuts/cache/{last_level_cache,cache_cntlr}.cc` | opera | exige LLC unificada e *write-back*; ver D8 e D10 |
| `COMMIT_REQ` no diretório | `pr_l1_pr_l2_dram_directory_msi/dram_directory_cntlr.cc` | opera | grava na NVM e passa M→S |
| `NvmCntlr` DONUTS (LoR/LoW) | `crash_consistency/donuts/nvm/nvm_cntlr.cc` | **esboço**: só repassa | LoR/LoW operam em `donuts_7.4` e `donuts-old` |
| `LogRowBuffer` | idem | criado, **não usado** | no 9.0 deste repositório, ver "*Logs* do DONUTS" |
| `EpochPredictor` | `crash_consistency/donuts/nvm/epoch_predictor.cc` | criado, **não consultado** | ver D5 |
| `WriteBufferPerfModel` | `common/performance_model/write_buffer_perf_model.*` | existe | ver D3; em `donuts_7.4`, o *write buffer* é a divisão do atraso de fila (`nvm_perf_model_constant.cc`, "FIX-ME: Gambiarra") |
| `HOOK_EPOCH_PERSISTED` | `common/system/hooks_manager.h` | declarado, **nunca emitido** | |

## Consultas de estatísticas no 9.0

- `common/crash_consistency/system_stats.h` e `system_stats_base.h` expõem consultas sem registrar
  métricas novas: tempo global, tempos simulado/de usuário, instruções, ciclos, EID corrente e
  acessos agregados de leitura/escrita à DRAM; tempos, instruções, ciclos e EID também podem ser
  consultados por core e em resumos.
- A consulta de DRAM soma as métricas que existem; slots de core sem controlador/métrica contam como
  zero, como no helper do fork 8.1. Isso cobre `DramCntlr`, não `TieredDramCntlr`/NUMA.
  `getEpochId` consulta o controlador do domínio e retorna zero quando não há `EpochManager`.
- Não foram portados `getProgramCounter`, `getLastPCtoDCache` nem as estruturas correspondentes:
  o `Core` 9.0 atual não fornece esses valores. Também não foram portadas as consultas de NVM/log ou
  o agregado DRAM+NVM, pois não há métricas atuais de `nvm.reads`, `nvm.writes` e `nvm.logs` para
  alimentá-las.

## Memória principal no 9.0: NVM e organizações da Figura 2.1

Implementado neste repositório em 15/12/2026; suíte `make regress_nvm`.

**Modelo de tempo** (`common/performance_model/nvm/`), escolhido por `perf_model/dram/technology`
(`dram`, o padrão, usa os modelos originais). As latências de leitura e de escrita vêm da seção
`[perf_model/<technology>]`; os valores são os da Tabela 2.3 da tese (`2-revisao.tex:305-328`), e o de
`nvm` é o da PCM (50/500 ns), por decisão do autor. `perf_model/dram/type` escolhe entre `constant` (uma
fila), `readwrite` (duas filas) e `normal` (latência sorteada); `ddr` e `cxl` são recusados com NVM.

**Fila de escrita** (`nvm_write_queue.*`, `[perf_model/dram/write_queue]`, desligada em `base.cfg`). O
diretório descarta a latência de escrita (`dram_cntlr_interface.cc:45-47`): sem a fila, ela só aparece em
`dram.total-write-access-latency` e quase não altera o tempo simulado. A fila cheia bloqueia o
controlador, leituras inclusive, até a escrita mais antiga terminar.

**Organizações** (`config/memory_organizations/`; a (b) e a (d) ligam a fila de escrita, e a (c) a herda da (b)):

| Figura 2.1 | Configuração | Estatísticas |
|---|---|---|
| (a) DRAM | `dram` (igual ao padrão) | `dram.*` |
| (b) NVM | `nvm` | `dram.*` (é a memória principal) |
| (c) DRAM como cache da NVM | `dram-cache` | DRAM em `dram-cache.*`; NVM em `dram.*` |
| (d) DRAM e NVM lado a lado | `hybrid` | DRAM em `dram.*`; NVM em `nvm.*`; páginas em `hybrid-memory.*` |

Na (d), `common/core/memory_subsystem/hybrid/`, cada memória tem o seu controlador e a sua largura de banda. O
programa marca regiões com `SimPlaceInNvm` e `SimPlaceInDram` (`include/sim_api.h`, múltiplos de 4 KB) e
`perf_model/hybrid/default_memory` define o destino do resto.

Limitações:

- neste modelo de fila não há bancos nem linhas (com `nvm_banks` há; ver "*Logs* do DONUTS"); a junção de escritas da fila ignora a
  época, o que precisa mudar antes de usá-la no DONUTS (ver D3);
- na (d): a página é alocada no primeiro acesso e não migra, logo a marcação vem antes dele; instruções e
  tabelas de páginas ficam na DRAM; as duas memórias usam o mesmo `type`; o `HitWhere` é `DRAM` para
  ambas, então a pilha de CPI não as separa; exige tradução de endereços com o alocador `baseline`, e
  CXL, NUMA, virtualização, MimicOS em espaço de usuário e hugetlbfs são recusados;
- `system_stats.h::getDramAccesses` soma só `dram.*`: na (b) são acessos à NVM, e na (d) não inclui `nvm.*`.

## Políticas de substituição do DONUTS no 9.0

Implementadas em 15/12/2026, em `common/crash_consistency/donuts/cache/replacement_policy/`; suíte
`make regress_replacement`. A LLC as usa quando `mechanism = donuts` (seção seguinte).

- `DirtyAwareCacheSet` aplica a regra comum: via livre; senão, a vítima é um bloco limpo; com o limiar atingido,
  `needsCommit()` avisa que a época precisa ser confirmada antes da inserção. Cada política só define o critério entre os candidatos.
- Cobre as 12 políticas do 9.0: `lru` (LRU-R), `lru_qbs`, `mru`, `nmru`, `nru`, `plru`, `srrip`, `srrip_qbs`, `random`,
  `round_robin`, `mplru` e `chirp`. As estatísticas são as das classes originais.
- Limiar: `<cache>/cache_set_threshold`, fração em (0, 1], 1 se ausente; arredonda para cima (o 8.1 truncava).
- Reescritas a partir da ideia, não portadas. D1 e D2 não existem aqui e têm teste próprio.
- Sem blocos sujos, removem o mesmo que a original, com duas exceções: `random` (a original usa a hora como semente;
  aqui a semente é fixa) e `round_robin` quando há via livre fora da vez (a original remove um bloco válido).
- Se todos os blocos limpos estiverem em `SHARED_UPGRADING`, também pedem o *commit*, pois não há o que remover.
- `plru` só aceita 4 ou 8 vias, como a original: não serve à LLC de 16 vias da `gainestown`.

Peculiaridades das originais, mantidas para que a comparação com o baseline isole o efeito dos blocos sujos:
a `nru` limpa as marcas após tantos acessos quantas são as vias, repetidos ou não (`cache_set_nru.cc`,
`m_num_bits_set`); as reservas de vias da `mplru` (níveis 4 e 5) removem o mesmo que o nível 3; a `chirp`, fora da TLB,
não recebe o PC, e o preditor fica com um único contador.

## *Commit* da época no 9.0

Implementado em 15/12/2026: `donuts::CommitCntlr`, em `common/crash_consistency/donuts/commit_cntlr.{h,cc}`; suíte
`make regress_commit`. Uso: `-c memory_organizations/nvm -g --crash_consistency/mechanism=donuts`.

Disparo:

- **conjunto:** a LLC vai inserir um bloco e o conjunto, sem via livre, atingiu `cache_set_threshold`
  (`prepareInsertion`, chamado em `handleMsgFromDramDirectory` antes da inserção);
- **cache inteira** (condição B): a LLC vai inserir um bloco, mesmo com via livre no conjunto, e os blocos sujos são ao
  menos `cache_threshold` do total de blocos (fração em (0, 1], 0,75 se ausente; arredonda para cima). Se as duas
  condições valem, a razão registrada é a do conjunto;
- **tempo ou instruções:** `epoch/max_interval_time` e `epoch/max_interval_instructions` (`HOOK_EPOCH_TIMEOUT`).

Passos, com todos os conjuntos travados:

1. as cópias das L1/L2 passam a S e entregam à LLC o valor novo, se o tiverem;
2. cada bloco M da LLC vai ao diretório em `COMMIT_REQ`, e de lá à NVM; ninguém espera a gravação. O envio
   começa no conjunto que atingiu o limiar (no conjunto 0, se foi um limite da época) e segue em sequência;
3. o bloco continua na LLC, em E (S em MSI), e o diretório acompanha;
4. `PERSIST_REQ` segue atrás da última escrita; ao chegar ao controlador da NVM, a época é dada por persistida.

Contagem dos blocos sujos (resolve o D10): cada conjunto tem seu contador (`DirtyAwareCacheSet`) e a LLC tem a soma; nada é
recontado na inserção. Só `CommitCntlr::trackState` os altera, os dois juntos, e quem muda o estado de um bloco da LLC tem
de chamá-lo, com o conjunto travado. Os lugares, todos em `parametric_dram_directory_msi/cache_cntlr.cc`:

- `setCacheState`: a inserção, o *upgrade* em curso e a limpeza feita pelo próprio *commit*;
- `processShmemReqFromPrevCache`: a passagem silenciosa de E para M;
- `updateCacheBlock`: o *upgrade* respondido pelo diretório, a perda do bloco e o rebaixamento.

Os demais pontos que escrevem M não ocorrem com o DONUTS: cache perfeita e `direct_access` são recusados, e
`markMMUPayloadDirty` (`cache_cntlr.h`, usado só pelo `TemporalPTEPrefetcher` com a gravação de *payloads*, que nenhum `.cfg`
liga) encerra a simulação com erro, porque suja um bloco da L2 sem trava e sem avisar a LLC nem o diretório. Um ponto novo
que mude o estado sem avisar é denunciado: o *commit* percorre todos os blocos e exige que cada contador termine em zero.

Travas: o *commit* solta a trava do próprio conjunto, toma todas em ordem crescente, confere de novo e, ao fim, solta
todas menos a sua. Ninguém espera um *commit* segurando uma trava. Os *hooks* `EPOCH_END` e `EPOCH_COMMITTED` rodam com a
hierarquia parada: não podem acessar a memória nem esperar por outro núcleo.

Estatísticas: `commit.blocks` (gravados na NVM), `commit.blocks-collected` (valor novo vindo de uma L1/L2) e
`epoch.commits-<razão>`. O `coherency-downgrades` das L1/L2 passa a incluir os do *commit*.

Recusa, com erro: memória principal que não seja NVM, NUCA, DRAM como cache da NVM, memória híbrida, `direct_access`, LLC
*write-through* ou perfeita, mais de uma LLC e mais de um domínio de épocas.

Limitações:

- sem recuperação: com ou sem *log* (seção seguinte), uma queda não é tratada;
- desempenho otimista: não se cobram a pausa dos núcleos, o recolhimento das L1/L2 (só contado) nem a leitura da LLC;
- se o diretório remove a entrada de um bloco M, o Sniper grava o bloco no meio da época (`processNullifyReq`); com um
  diretório menor que a LLC isso é frequente; com a LoR, o *row buffer* de *log* é fechado antes dessa escrita;
- `EPOCH_PERSISTED` ocorre quando o controlador recebe a última escrita, não quando ela termina nas células;
- a fila de escrita da NVM pode juntar escritas de épocas diferentes (`perf_model/dram/write_queue/merging`);
- os núcleos não esperam as gravações, mas a fila de escrita cheia bloqueia as leituras, então o tempo simulado depende de
  `[perf_model/dram/write_queue] parallel_writes`. Padrão: 8, a partir de Hay et al. (MICRO 2011,
  <https://doi.org/10.1145/2155620.2155642>, seção 4.1.3 e Tabela 2): 8 bancos por *rank* e corrente para 560 bits por vez;
  com gravação só dos bits alterados, em média 69 por bloco, cabem 8 blocos (conta nossa a partir desses dados). Sem gravação
  diferencial cabe 1, e com *Flip-N-Write*, 2. Na PCM de 500 ns, 8 equivale a 1,02 GB/s. O valor é da PCM; para reproduzir o
  Optane medido (2,3 GB/s por DIMM, Yang et al., FAST 2020) use 11 com os 300 ns de `technology = optane`. Os 12,8 GB/s da
  tese são a taxa do canal (`per_controller_bandwidth`), não a de gravação nas células. FFT `-m 14`, época de 100 µs, tempo
  simulado: 4,43 ms sem o mecanismo; com ele, 13,56 ms (1), 8,23 ms (2), 5,17 ms (8), 4,55 ms (32) e 4,46 ms (sem a fila);
- com `persist/mode = burst` (padrão), todos os blocos são enviados no próprio *commit*.

### Persistência em segundo plano (`persist/mode = paced`)

Implementada em 17/12/2026, ainda sem *commit* no git. Comportamento e chaves: `HOW-TO-USE.md`, seção 4.1.

- Blocos pendentes ficam em M na LLC (`DirtyAwareCacheSet::setPending`, `CommitCntlr::m_pending`); uma cache acima só os
  recebe em S (`copyDataFromNextLevel`), e toda escrita volta à LLC (`beforeWrite`).
- Controle de fluxo: mensagens `COMMIT_ACK_REQ` e `COMMIT_ACK_REP` (LLC, diretório, memória), com a resposta no instante
  em que a escrita sai da fila (`NvmWriteQueue::getLastCompletion`).
- Ritmo: o Sniper processa uma mensagem assim que ela é enviada, mesmo que o instante simulado dela seja futuro. Por
  isso a resposta só é registrada, e a escrita seguinte sai quando o relógio global chega a esse instante
  (`HOOK_PERIODIC`, no máximo um *quantum* da barreira depois, com o carimbo do instante da resposta). Sem isso a época
  inteira era persistida no futuro, e as leituras não viam as escritas (teste `drain-pacing`).
- Ordem: `PersistOrder` (`persist_order.{h,cc}`), teste de unidade em `testing/log/persist_order_test.cc`.
- Verificação: casos `drain-*` de `testing/test_commit.py` (estados, dois núcleos, contadores e estresse com valores,
  três protocolos) e `persist-background*`.
- Defeito corrigido (MSI, aborto `Tried to read in next-level cache`): entre dois núcleos à espera da mesma resposta
  do diretório o *lock* do conjunto podia ficar livre, e um *commit* rebaixava o bloco já concedido ao seguinte.
  `CommitCntlr::lockSets` agora espera o fim do atendimento (`CacheMasterCntlr::m_serving_replies`). Reproduzido com um
  atraso artificial nessa passagem (1 falha em 4 sem a correção, 0 em 20 com ela); sem o atraso, 3 em 10. No burst a
  falha é possível pelo código, mas não apareceu em 10 execuções.
- Limitações: a escrita em bloco pendente e a substituição não esperam vaga na fila (só a fila de escrita cheia atrasa as
  leituras); uma leitura não é atendida pela própria fila (seção do *write buffer* na tese); a pausa do *commit* que
  espera a época anterior é aplicada quando a memória responde, no próximo acesso de cada núcleo (`core_pause`).

### *Write buffers* e controlador de escrita (todos os sistemas)

Implementados em 17/12/2026, sem *commit* no git. Chaves: `HOW-TO-USE.md`, seção 4.7.

- `WriteBuffer` (`common/performance_model/write_buffer.{h,cc}`, teste em `testing/write_buffer/`): entre caches, em
  `CacheCntlr::chargeWriteBuffer`; da LLC à memória, `sendToWriteBuffer`, liberado pela mensagem `WRITE_BUFFER_REQ`.
  Só modela tempo; `writeback` por coerência não passa por ele. Quem espera vaga forma fila: uma
  escrita encontra à frente todas as que chegaram até o seu instante e não saíram; a que chega num instante posterior
  não a atrasa (os acessos vêm fora de ordem). Verificado em 17/12/2026 contra uma referência que guarda todas as
  entradas (6 milhões de operações aleatórias) e contra um modelo independente de fila FIFO com N lugares (3 milhões de
  escritas). Defeitos da primeira versão, corrigidos: escrita futura atrasava a anterior; escritas simultâneas num
  buffer cheio não faziam fila; na rajada, entradas ainda ocupadas eram esquecidas e a espera não era contada; quem
  esperava era liberado cedo quando havia mais escritas que lugares. Medidas com *write buffer* finito anteriores a essas
  correções não valem.
- `NvmWriteQueue`: `ReadPriority` e `reorder` (teste em `testing/nvm/nvm_write_queue_test.cc`). Com `frfcfs`, a fila é
  avançada por acessos e por `HOOK_PERIODIC`.
- A persistência de uma época conta a partir do aceite da última escrita na fila (`NvmPerfModel::acceptWrites`); antes
  contava a chegada do pedido, e a pausa do *commit* saía quase de graça (teste `drain-stall`).
- `nvm_banks.cfg` usa o mapeamento `xor` (conflito entre o bloco lido e o substituído).

## *Logs* do DONUTS no 9.0: LoR, LoW e híbrido

LoR implementada em 16/12/2026; LoW em ondas, híbrido e bancos da NVM em 17/12/2026, em
`common/crash_consistency/donuts/log/` e `common/performance_model/nvm/`; suíte `make regress_log`. Desligado por padrão.
`perf_model/nvm/log_policy` aceita `none`, `lor`, `low` e `hybrid`. Uso da LoR:

```sh
-c memory_organizations/nvm -g --crash_consistency/mechanism=donuts -g --perf_model/nvm/log_policy=lor \
-g --perf_model/nvm/log_row_buffer/size=4096 -g --perf_model/nvm/log_row_buffer/flush_latency=40 \
-g --perf_model/dram/write_queue/merging=false
```

`size` (bytes) e `flush_latency` (ns) não têm padrão; `record_size` é 64 B. A capacidade é `size / record_size`.

Comportamento da LoR (Cap. 4 da tese; onde ela e o artigo divergem, vale a tese, por decisão do autor):

- cada leitura da NVM gera um registro (`LogNvmCntlr`), sem custo enquanto o banco de *log* está livre;
- a primeira modificação, numa época, de um bloco que está na LLC desde uma anterior gera um `LOG_REQ`, sem dado no
  canal. A LLC guarda a época de cada bloco (`CommitCntlr::m_block_eids`): a da requisição à memória ou a da última
  modificação registrada;
- o *commit* envia `LOG_CHECKPOINT_REQ` antes das escritas, que não chegam às células antes de o *row buffer* fechar;
- o *row buffer* fecha quando enche, no *commit* e antes de uma escrita cujo registro ainda está nele. O fechamento
  ocupa o banco por `flush_latency`: quem o encheu não espera; esperam as leituras que chegam durante o fechamento e as
  escritas que dependem dele (estas, mantendo a entrada na fila de escrita);
- fora da região de interesse os registros são contados, mas não custam tempo.

Estatísticas (`log.*`): `records`, `requests` (primeiras modificações), `flushes-full`, `flushes-checkpoint`,
`flushes-order`, `total-read-delay` e `total-write-delay`.

Exige `write_queue` ligada e sem junção de escritas (ela ignora a época, D3).

### Bancos e linhas da NVM (R4)

`-c memory_organizations/nvm -c nvm_banks` (`perf_model/nvm/banks/enabled`). `NvmRowDevice` estende o modelo `ddr` do
Sniper: a linha fica aberta até outra ser necessária e, se modificada, só então é gravada nas células
(`cell_write_latency`, com `cell_write_interval` por *rank*); no fim da época todas são gravadas. Estatísticas:
`dram-banks.cell-writes`. Valores padrão (DDR5 de 32 bancos, linha de 4 KB, STT-MRAM Everspin) vêm do script
`scripts/simular_low.py` da tese; as fontes deles não foram verificadas. Com os bancos, `dram/technology` não define
latências.

### LoW em ondas e híbrido

`log_policy=low` ou `hybrid`; ambos exigem os bancos, além de `log_row_buffer/size` e `flush_latency`.

- LoW (`subsubsec:DonutsOndas`): um registro por escrita na NVM. Cada onda tem no máximo uma linha por banco; o *log*
  fecha quando enche, no fim da época e quando uma leitura ou escrita precisa de outra linha de um banco com registro
  pendente. As linhas de dados só fecham depois do *log*.
- `perf_model/nvm/low/waves=false`: comportamento publicado, sem garantia de ordem; o *log* fecha só quando enche e no
  *commit*, e a escrita que registra espera o fechamento em andamento.
- Híbrido (`sec:DonutsHibrida`): `EpochPredictor` consulta uma cache de regiões do PC (bits mais significativos,
  `perf_model/epoch_predictor/region_size` em bytes). Região presente: a política não padrão; ausente: `default_mode`
  (padrão `low`). `size`, `associativity` (sem padrão), `replacement_policy` e `threshold` configuráveis. O PC é o do
  último acesso à memória do núcleo que disparou o *commit* (no *timeout*, o núcleo 0). LoR e LoW dividem um *row
  buffer*, fechado na troca (`log.flushes-switch`).

Estatísticas adicionais: `log.waves`, `wave-writes`, `flushes-conflict`, `flushes-read`, `flushes-end`,
`write-buffer-full`, `flushes-switch`; `predictor.epochs-lor`, `epochs-low`, `hits`, `wrong-lor`, `wrong-low`,
`insertions`, `removals`, `replacements`.

Limitações:

- um único banco de *log*, sem regiões de *log*, um controlador, um canal e um *rank* (o script da tese usa dois
  subcanais); sem t_act; na LoR, o *log* não disputa os bancos de dados;
- a época é dada como persistida na chegada do `PERSIST_REQ`, embora ondas em espera cheguem às células depois;
  escritas ainda em espera no fim da simulação não são emitidas;
- sem marca de época persistida, sem conteúdo dos registros e sem recuperação; gravações do *log* nas células não são
  contadas em bytes nem em energia;
- preditor no `CommitCntlr` (na tese, no controlador de memória); a primeira época não é prevista; no *replay* de
  *trace* o PC é o traduzido (`va2pa`);
- o artigo (§6.1.2) cobra o fechamento do pedido que estoura o *buffer*, e aqui quem paga é quem vem depois.

## Defeitos conhecidos

Estado: **R** = reproduzido; **L** = confirmado por leitura do código, sem execução.

| # | Onde | Defeito | Estado |
|---|---|---|---|
| D1 | `cache_set_lru.cc` (8.1) e `cache_set_lrur.cc` (7.4) | `index` começa em 0 e a busca usa `m_lru_bits[i] > max_bits` com `max_bits = 0`. Se o único bloco limpo for o MRU (bits 0), nenhum candidato vence e a via 0 é escolhida, **mesmo suja**. Resultado: um bloco sujo é removido no meio da época, sem *commit*. | R: `docs/donuts/evidencias/lrur_logica_extraida.cc` (lógica transcrita; 10.598 remoções sujas em 10⁶ acessos aleatórios). Falta confirmar no simulador e medir o efeito nos resultados publicados. |
| D2 | idem | No caminho do limiar, a via é devolvida sem `moveToMRU`: o bloco recém-inserido fica em LRU e sai na falta seguinte. | R: mesma evidência, caso 2 |
| D3 | `write_buffer_perf_model.cc` | `m_total_latency` nunca é somado (a estatística é sempre 0, e `getAvgLatency` divide por zero se não houver inserções); `m_total_queueing_delay` não é inicializado; `flushAll` soma `n` vezes a mesma entrada; o *coalescing* compara só o endereço, não a época (a tese, Cap. 4, já aponta). | L |
| D4 | `epoch_manager.cc` (construtor) | `core_id` nunca avança: com 3 ou mais domínios, `m_cntlrs_map` aponta núcleos para o domínio errado. Com 1 domínio (DONUTS), não ocorre. | L |
| D5 | `epoch_predictor.cc` | O construtor executa inserções e `printf` de teste; o padrão de `replacement_policy` é `"low"`, que não é uma política de cache; sem `size` configurado, `UINT32_MAX % associatividade ≠ 0` dispara a asserção. | L |
| D6 | `donuts/nvm/nvm_cntlr.cc` | `registerStatsMetric(..., reinterpret_cast<UInt64*>(&m_log_policy.current))` lê 8 bytes de um `enum class` de 4: comportamento indefinido. | L |
| D7 | `donuts/nvm/nvm_cntlr.cc` | LoR/LoW, `LogRowBuffer` e preditor não estão ligados ao fluxo. | L |
| D8 | `cache_cntlr.cc`, `dram_directory_cntlr.cc`, `epoch_cntlr.cc` | `printf` a cada *commit* e a cada bloco, inclusive a cache inteira (`printCache`): custa tempo de simulação e polui a saída. | L |
| D9 | `donuts/cache/cache_cntlr.cc::checkpoint` | Sem blocos sujos, o *timeout* não faz *commit* nem reinicia o *watchdog*, que volta a disparar a cada verificação periódica. Pergunta ao autor: uma época sem escritas deve ser encerrada? | L |
| D10 | `last_level_cache.cc::insertSingleLine` | `getCapacityUsed()` percorre todos os conjuntos e vias **a cada inserção na LLC** (O(conjuntos×vias) no caminho crítico da simulação). Mantenha um contador incremental de blocos sujos. | L |
| D11 | `system_stats.h::getCycles` | Divide o tempo global pelo período DVFS **atual**, não integra mudanças de frequência. Ex.: 10 ns a 1 GHz e depois 10 ns a 2 GHz resultam em 40 pelo getter, mas 30 ciclos acumulados. | L |
| D12 | `system_stats.h::getSimTime/getUserTime` | Leem `ShmemPerfModel`, atualizado pelos caminhos de memória, não o tempo de execução do `PerformanceModel`. Uma fase só de computação pode avançar o core e deixar esses valores inalterados. | L |
| D13 | `system_stats.h::getDramAccesses` | Lê `dram.reads/writes`. `TieredDramCntlr` herda esses contadores, mas atualiza `tierN_*` ou `numa_node*`; nessa configuração o getter reporta zero apesar dos acessos. | L |
| D14 | Consultas de `system_stats.h` | Não formam snapshot sincronizado: instruções, tempos SHMEM, métricas DRAM e tempo global são campos não atômicos/sem lock. Chamadas concorrentes, por exemplo de um hook de época enquanto outros cores executam, podem ler estado inconsistente ou causar data race. | L |
| D15 | `system_stats.h::getInstructionsSummary` | IDs repetidos são somados repetidamente por `getTotalInstructions`, mas colapsados no mapa de `getInstructionsPerCore`; com `{0, 0}`, o total do resumo difere da soma pedida. | L |
| D16 | `replacement_policy/cache_set_{mru,nmru,nru,plru,random,round_robin,srrip}.cc` (8.1) | Escolhem a vítima **antes** de verificar o limiar. Com todos os blocos sujos, MRU, NMRU e NRU abortam e Random e Round-Robin entram em recursão sem fim; PLRU e SRRIP abortam assim que o critério aponta um bloco sujo. Não afetavam resultados: a fábrica só aceita a LRU. Não existe na versão do 9.0. | L |

Pendências registradas na própria tese, que não se repetem aqui: Cap. 4, marcadores `AUTHOR_INPUT`
(regra de remodificação da LoR, ondas da LoW, ordem FIFO do *write buffer*, preditor), e Cap. 5,
`sec:AvalLimitacoes` (estouro do contador de latência, latência do *flush* do *log* no *commit*
em `donuts_7.4`).

## Portagem para o 9.0: arquivos do upstream que o DONUTS 8.1 alterou

`d8.1` = linhas alteradas pelo DONUTS (`git diff 9ccff91 a749219`). `Δ9.0` = linhas que diferem
entre o arquivo da base 8.1 (`9ccff91`) e o deste repositório. Δ9.0 grande indica conflito:
reescreva sobre o 9.0 em vez de aplicar o *patch*.

| Arquivo | d8.1 | Δ9.0 |
|---|---|---|
| `parametric_dram_directory_msi/cache_cntlr.cc` | +50/−3 | 5322 |
| `parametric_dram_directory_msi/memory_manager.cc` | +3/−4 | 1577 |
| `cache/cache.cc` | +108/−6 | 952 |
| `run-sniper` | +2/−3 | 973 |
| `config/base.cfg` | +76/−2 | 279 |
| `parametric_dram_directory_msi/cache_cntlr.h` | +18/−1 | 255 |
| `cache/cache.h`, `cache_block_info.h`, `cache_set.cc` | +36, +10, +25 | 187, 180, 112 |
| `system/simulator.cc` | +7/−4 | 103 |
| `system/hooks_manager.{h,cc}` | +145/−116 (API reescrita com `std::function`) | 8 |
| `dram/dram_cntlr_interface.{h,cc}`, `pr_l1_pr_l2.../dram_cntlr.{h,cc}` | +126/−31 | 57 (9.0 acrescentou `is_metadata`) |
| `performance_model/dram_perf_model*.{h,cc}` | +47/−6 | 92 (9.0 acrescentou `suffix`, `is_metadata` e os tipos `ddr` e `cxl`) |
| `Makefile.common` | +1/−1 | removido (o build agora é CMake) |

Pontos do 9.0 que interessam à NVM: a fábrica `DramPerfModel::createDramPerfModel(type, suffix)`
(`dram_perf_model.cc`), o `TieredDramCntlr` para CXL/NUMA (`memory_manager.cc:271-300`) e o
modelo `readwrite`, que já separa as filas de leitura e de escrita, mas usa uma única latência.
