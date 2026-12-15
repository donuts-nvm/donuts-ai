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
| `LogRowBuffer` | idem | criado, **não usado** | |
| `EpochPredictor` | `crash_consistency/donuts/nvm/epoch_predictor.cc` | criado, **não consultado** | ver D5 |
| `WriteBufferPerfModel` | `common/performance_model/write_buffer_perf_model.*` | existe | ver D3; em `donuts_7.4`, o *write buffer* é a divisão do atraso de fila (`nvm_perf_model_constant.cc`, "FIX-ME: Gambiarra") |
| `HOOK_EPOCH_PERSISTED` | `common/system/hooks_manager.h` | declarado, **nunca emitido** | |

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
