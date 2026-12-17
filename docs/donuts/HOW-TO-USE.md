# Como usar o DONUTS neste simulador (Sniper 9.0)

Todos os mecanismos vêm **desligados**: sem as chaves abaixo, o simulador se comporta como o Sniper original.

> **Antes de medir.** Leia a seção [Problemas conhecidos](#9-problemas-conhecidos-e-o-que-não-existe): os tempos da
> LoW em ondas ainda **não são confiáveis**, e a pausa do *commit* não é cobrada.

Sumário: [1. Compilar](#1-compilar) · [2. Primeira execução](#2-primeira-execução) · [3. Montar o .cfg](#3-como-montar-o-arquivo-cfg) ·
[4. Todas as chaves](#4-todas-as-chaves) · [5. Ligar e desligar](#5-ligar-e-desligar-cada-funcionalidade) ·
[6. Receitas](#6-receitas-de-experimentos) · [7. Cargas](#7-como-rodar-as-cargas) · [8. Resultados](#8-como-ler-os-resultados) ·
[9. Problemas conhecidos](#9-problemas-conhecidos-e-o-que-não-existe)

## 1. Compilar

```sh
make -j16                      # gera build/default
```

## 2. Primeira execução

```sh
# DONUTS com LoR, no FFT que acompanha o repositório
./run-sniper -d /tmp/donuts-lor -n 1 -c gainestown -c memory_organizations/nvm \
  -g --crash_consistency/mechanism=donuts \
  -g --perf_model/nvm/log_policy=lor \
  -g --perf_model/nvm/log_row_buffer/size=4096 \
  -g --perf_model/nvm/log_row_buffer/flush_latency=40 \
  -g --perf_model/dram/write_queue/merging=false \
  --roi -- ./test/fft/fft -p 1 -t
```

`-d` é o diretório dos resultados. Sem ele, o Sniper grava no diretório corrente e sobrescreve o que houver.

## 3. Como montar o arquivo .cfg

### Ordem de precedência

O Sniper lê, nesta ordem, e **o último valor vence**: `config/base.cfg` (sempre), cada `-c` da esquerda para a
direita e cada `-g`. `-c` aceita o nome de um arquivo de `config/` sem `.cfg` ou o caminho de um arquivo seu.

| Parte | Para quê |
|---|---|
| `-c gainestown` | processador e caches |
| `-c memory_organizations/nvm` | NVM (PCM) como memória principal, com a fila de escrita |
| `-c nvm_banks` | bancos e linhas na NVM; **obrigatório para `low` e `hybrid`** |
| `-c meu-experimento.cfg` | suas escolhas |

Organizações de memória em `config/memory_organizations/`: `dram` (padrão), `nvm`, `dram-cache` e `hybrid`.
**O DONUTS só aceita `nvm`.**

### Sintaxe

```ini
[secao/subsecao]
chave = valor      # comentário
```

Na linha de comando, a mesma chave é `-g --secao/subsecao/chave=valor`.

### Exemplo completo

Salve como `donuts.cfg` e use
`-c gainestown -c memory_organizations/nvm -c nvm_banks -c /caminho/donuts.cfg`:

```ini
[crash_consistency]
mechanism = donuts

[crash_consistency/donuts]
persist_at_cells = true

[perf_model/nvm]
log_policy = hybrid            # none | lor | low | hybrid

[perf_model/nvm/log_row_buffer]
size = 4096
flush_latency = 40

[perf_model/nvm/low]
waves = true

[perf_model/nvm/log_regions]
enabled = true

[perf_model/epoch_predictor]
size = 64
associativity = 4
replacement_policy = lru
default_mode = low

[perf_model/l3_cache]
cache_set_threshold = 1.0
cache_threshold = 0.75

[epoch]
max_interval_time = 50000000   # 50 ms
```

## 4. Todas as chaves

"Sem padrão" significa que a chave é obrigatória quando a funcionalidade que a usa está ligada.

### 4.1 Mecanismo e *commit*

| Chave | Valores | Padrão | Efeito |
|---|---|---|---|
| `crash_consistency/mechanism` | `none`, `donuts` | `none` | liga épocas, LRU-R e *commit* |
| `crash_consistency/donuts/persist/mode` | `burst`, `paced` | `burst` | `burst`: o *commit* envia todos os blocos de uma vez. `paced`: os blocos ficam sujos na LLC e saem em segundo plano (ver abaixo). Exige a fila de escrita e LLC abaixo da L1; não combina com as ondas da LoW |
| `crash_consistency/donuts/persist/order` | `sequential`, `fullest_first`, `balanced` | `sequential` | ordem de envio, só com `paced` |
| `crash_consistency/donuts/persist/max_occupancy` | fração em (0, 1] | `0.8` | escritas em voo, como fração do menor entre `write_queue/num_entries` e as entradas do *write buffer* da LLC, se houver (no mínimo 1) |
| `crash_consistency/donuts/persist_at_cells` | `true`, `false` | `false` | `true`: a época só está persistida quando a última escrita e o ponteiro estão nas células. `false`: quando a fila de escrita aceita a última escrita. Exige a fila de escrita |
| `perf_model/l3_cache/cache_set_threshold` | fração em (0, 1] | `1.0` | condição A: fração das vias de um conjunto com blocos sujos que encerra a época |
| `perf_model/l3_cache/cache_threshold` | fração em (0, 1] | `0.75` | condição B: fração dos blocos da LLC sujos que encerra a época |
| `epoch/max_interval_time` | ns, 0 ou mais | `0` (sem limite) | condição C, por tempo. Não pode ser menor que `clock_skew_minimization/barrier/quantum` |
| `epoch/max_interval_instructions` | instruções, 0 ou mais | `0` (sem limite) | condição C, por instruções. Não pode ser menor que `core/hook_periodic_ins/ins_global` |
| `perf_model/l3_cache/replacement_policy` | `lru`, `lru_qbs`, `mru`, `nmru`, `nru`, `plru`, `srrip`, `srrip_qbs`, `random`, `round_robin`, `mplru`, `chirp` | `lru` | política da LLC; com o DONUTS, a versão que não remove blocos sujos (LRU-R no caso da `lru`). `plru` exige 4 ou 8 vias |

`epoch/shared_cores` e `epoch/similar_to_level` dividem os núcleos em domínios de épocas. O DONUTS aceita **um só
domínio**: deixe os dois em 0.

#### Persistência em segundo plano (`paced`)

```sh
-g --crash_consistency/donuts/persist/mode=paced -g --crash_consistency/donuts/persist/order=balanced
```

- No *commit*, as cópias da L1 e L2 passam a compartilhadas e o bloco fica **pendente**: sujo na LLC, à espera da vez.
- Há no máximo `max_occupancy` × entradas escritas em voo. A memória confirma cada uma quando ela sai da fila, e a
  confirmação libera o envio da próxima, no instante simulado em que ela ocorre.
- Uma escrita em bloco pendente envia antes o valor antigo.
- Um bloco pendente pode ser substituído, o que o grava. Ele não conta nos limiares da época nova.
- Só uma época é persistida por vez. Um *commit* que ainda encontre blocos pendentes da anterior envia todos e para os
  núcleos até ela ser persistida.

Ordens: `sequential` começa no conjunto que causou o *commit* e segue pelo índice; `fullest_first` esvazia um conjunto
por vez, do mais cheio ao mais vazio; `balanced` envia um bloco do conjunto que causou o *commit* e depois um bloco por
vez do conjunto mais cheio no momento.

### 4.2 *Log*

| Chave | Valores | Padrão | Efeito |
|---|---|---|---|
| `perf_model/nvm/log_policy` | `none` | **padrão** | sem *log*: só épocas e *checkpoint* |
| | `lor` | | *Logging-on-Read*: registra cada leitura da NVM e a primeira modificação, na época, de um bloco antigo da LLC |
| | `low` | | *Logging-on-Write*: um registro por escrita na NVM. Exige os bancos |
| | `hybrid` | | escolhe LoR ou LoW a cada época, pelo preditor. Exige os bancos |
| `perf_model/nvm/log_row_buffer/size` | bytes, ao menos um registro | sem padrão | capacidade do *row buffer* de *log* |
| `perf_model/nvm/log_row_buffer/flush_latency` | ns, 0 ou mais | sem padrão | tempo para gravar o *row buffer* nas células |
| `perf_model/nvm/log_row_buffer/record_size` | bytes, ao menos um bloco (64) | `64` | tamanho de um registro |
| `perf_model/nvm/low/waves` | `true`, `false` | `true` | `true`: escritas em ondas, o registro vai às células antes do dado. `false`: como nos resultados publicados, **sem garantia de ordem** |

A chave é `perf_model/nvm/...` para qualquer tecnologia (`pcm`, `optane` etc.).

### 4.3 Regiões de *log*

Exigem um *log* e `persist_at_cells = true`.

| Chave | Valores | Padrão | Efeito |
|---|---|---|---|
| `perf_model/nvm/log_regions/enabled` | `true`, `false` | `false` | cada época usa uma região, em rodízio |
| `.../count` | 2 a 1024 | `2` | o *commit* espera a época que usou a próxima região persistir |
| `.../size` | bytes por região | `1073741824` (1 GB) | o padrão é para nunca encher |
| `.../early_commit_fraction` | fração em (0, 1] | `0.9` | com os registros nessa fração da região, a época termina |

### 4.4 *Epoch Predictor* (só com `hybrid`)

| Chave | Valores | Padrão | Efeito |
|---|---|---|---|
| `perf_model/epoch_predictor/size` | regiões | sem padrão | entradas da cache de regiões |
| `.../associativity` | vias | sem padrão | `size / associativity` tem de ser potência de dois |
| `.../replacement_policy` | `lru`, `random`, `plru`, `nru`, `srrip` e as demais das caches | `lru` | substituição da cache de regiões |
| `.../region_size` | bytes, potência de dois | `64` | o PC sem os bits baixos; 64 = os 26 bits altos de um PC de 32 bits |
| `.../threshold` | fração em (0, 1] | `0.5` | LoR é melhor se `modificados / registrados pela LoR >= threshold` |
| `.../default_mode` | `low`, `lor` | `low` | estratégia das regiões ausentes da cache; as presentes usam a outra |

### 4.5 Bancos da NVM

`-c nvm_banks` liga e configura tudo. Com os bancos, as latências vêm de `perf_model/dram/ddr`, e
`read_latency`, `write_latency` e `perf_model/dram/type` **não são usados**.

| Chave | Valor em `nvm_banks.cfg` | Efeito |
|---|---|---|
| `perf_model/nvm/banks/enabled` | `true` | bancos e linhas |
| `perf_model/nvm/banks/cell_write_latency` | `380` ns | gravar uma linha modificada nas células |
| `perf_model/nvm/banks/cell_write_interval` | `47.5` ns (0 = sem limite) | intervalo mínimo entre gravações num *rank* |
| `perf_model/dram/ddr/num_banks` | `32` | bancos |
| `perf_model/dram/ddr/dram_page_size` | `64` blocos (4 KB) | linha |
| `perf_model/dram/ddr/bank_open_delay` | `135` ns | abrir uma linha (tRCD) |
| `perf_model/dram/ddr/bank_close_delay` | `16` ns | fechar uma linha não modificada |
| `perf_model/dram/ddr/access_cost` | `16` ns | CAS |
| `perf_model/dram/ddr/open_row_policy` | tem de ser `true` | |
| `perf_model/dram/ddr/bank_keep_open` | tem de ser `>= 1e9` ns | |

As latências são de DDR5 com células STT-MRAM, copiadas do modelo da tese; as fontes não foram conferidas.

### 4.6 Fila de escrita e tecnologia

| Chave | Padrão | Efeito |
|---|---|---|
| `perf_model/dram/technology` | `pcm` em `memory_organizations/nvm` | `nvm`, `optane`, `pcm`, `stt-ram`, `memristor`, `reram` (sem bancos) |
| `perf_model/<tecnologia>/read_latency`, `write_latency` | ver `base.cfg` | ns; sem bancos |
| `perf_model/dram/write_queue/enabled` | `true` em `nvm` | obrigatória com *log*, bancos e `persist_at_cells` |
| `.../num_entries` | `32` | escritas aceitas e não terminadas; também a capacidade das ondas |
| `.../parallel_writes` | `8` | escritas simultâneas |
| `.../merging` | `true` (`false` em `nvm_banks`) | **tem de ser `false` com *log*** |
| `.../enqueue_latency` | `0` | ns |

`nvm_banks` usa o mapeamento `xor`: os bits do banco são combinados com bits de *tag* da LLC (a partir do bit 19 do
endereço, para a L3 de 8 MB e 16 vias do `gainestown`; com outra LLC, ajuste `perf_model/dram/ddr/xor/xor_offset`).
Sem isso, o bloco lido e o bloco sujo que ele substitui caem no mesmo banco, em linhas diferentes, e cada um fecha a
linha do outro (Zhang, Zhu e Zhang, MICRO 2000, https://doi.org/10.1109/MICRO.2000.898056).

### 4.7 *Write buffers* e o controlador de escrita

Valem para qualquer sistema, com ou sem DONUTS. Use as mesmas opções na referência e no mecanismo comparado.

| Chave | Valores | Padrão | Efeito |
|---|---|---|---|
| `perf_model/<cache>/write_buffer/mode` | `ideal`, `none`, `finite` | `ideal` | blocos que saem da cache (`l1_dcache`, `l2_cache`, `l3_cache`). `ideal`: sem custo, como no Sniper. `none`: quem envia espera o nível de baixo receber. `finite`: só espera com o *buffer* cheio |
| `perf_model/<cache>/write_buffer/num_entries` | 1 a 65535 | 8, 16, 64 | entradas, com `finite` |
| `perf_model/dram/write_queue/read_priority` | `none`, `threshold`, `one_write`, `always` | `none` | quanto uma leitura espera pelas escritas: até as que acharam a fila cheia terem vaga; até a fila ficar abaixo do limiar; no máximo até a próxima escrita terminar; nunca |
| `.../read_priority_threshold` | (0, 1] | `0.8` | limiar de `threshold` e `one_write` |
| `.../scheduler` | `fifo`, `frfcfs` | `fifo` | `frfcfs`: a escrita só vai à memória quando há um escritor livre, e as de linha aberta vão primeiro. Só com NVM |

Só o tempo é modelado nos *write buffers*: a coerência não muda. `one_write` é uma simplificação deste projeto, e
`always` é um limite otimista. A fila de escrita também vale para DRAM. O *commit* do DONUTS passa pelo *write buffer*
da LLC. Estatísticas: `<cache>.write-buffer-writes`, `write-buffer-full`, `write-buffer-wait`.

## 5. Ligar e desligar cada funcionalidade

| Funcionalidade | Desligar | Ligar |
|---|---|---|
| DONUTS inteiro | `mechanism=none` | `mechanism=donuts` |
| *Log* (nem registro nem custo) | `log_policy=none` | `lor`, `low`, `hybrid` |
| Custo do *log*, mantendo os registros contados | ver abaixo | `flush_latency=40` |
| Ondas da LoW | `low/waves=false` | `true` |
| Híbrido | `log_policy=lor` ou `low` | `hybrid` |
| Bancos e linhas | sem `-c nvm_banks` | `-c nvm_banks` |
| Gravação nas células sem custo | `banks/cell_write_latency=0` | `380` |
| Época persistida nas células | `persist_at_cells=false` | `true` |
| Regiões de *log* | `log_regions/enabled=false` | `true` |
| Envio em segundo plano | `persist/mode=burst` | `paced` |
| *Write buffer* de uma cache | `write_buffer/mode=ideal` | `none`, `finite` |
| Prioridade para leituras | `write_queue/read_priority=none` | `threshold`, `one_write`, `always` |
| Reordenação das escritas | `write_queue/scheduler=fifo` | `frfcfs` |
| *Commit* por capacidade (B) | `cache_threshold=1` (na prática, a condição A dispara antes) | fração menor |
| *Commit* por tempo ou instruções (C) | `max_interval_*=0` | valor > 0 |

**Não podem ser desligados:** o *commit* por conjunto (condição A) e a LRU-R. São eles que impedem um bloco sujo
de sair da LLC no meio da época.

### "Quero o DONUTS sem o custo do *log* via PIM"

Há duas formas:

1. **Sem *log* nenhum:** `log_policy=none`. Nada é registrado.
2. **Com *log* "de graça":** os registros são feitos e contados, sem custar tempo:

   ```sh
   -g --perf_model/nvm/log_row_buffer/flush_latency=0 \
   -g --perf_model/nvm/low/waves=false        # para low e hybrid
   ```

   No FFT, `lor`, `low` sem ondas e `hybrid` sem ondas dão assim **exatamente** o tempo da execução sem *log*.
   **Com ondas não dão**: mesmo com custo zero, elas mudam a ordem das escritas, e o tempo muda um pouco.

## 6. Receitas de experimentos

Para comparar, use **os mesmos** `-c` em todas as execuções, inclusive na de referência. Defina:

```sh
BASE="-n 1 -c gainestown -c memory_organizations/nvm -c nvm_banks"
DONUTS="-g --crash_consistency/mechanism=donuts"
LOG="-g --perf_model/nvm/log_row_buffer/size=4096 -g --perf_model/nvm/log_row_buffer/flush_latency=40"
```

| Experimento | Opções |
|---|---|
| Referência, sem *checkpoint* | `$BASE` |
| Só *checkpoint*, sem *log* | `$BASE $DONUTS` |
| LoR | `$BASE $DONUTS $LOG -g --perf_model/nvm/log_policy=lor` |
| LoW em ondas | `$BASE $DONUTS $LOG -g --perf_model/nvm/log_policy=low` |
| LoW publicada | `... log_policy=low -g --perf_model/nvm/low/waves=false` |
| Híbrido | `... log_policy=hybrid -g --perf_model/epoch_predictor/size=64 -g --perf_model/epoch_predictor/associativity=4` |

Sem `nvm_banks` (só `none` e `lor`), acrescente `-g --perf_model/dram/write_queue/merging=false` **também na
referência**.

## 7. Como rodar as cargas

**Programa:** `./run-sniper -d <dir> <opções> -- ./programa argumentos`. Com `--roi`, mede só a região marcada no
programa.

**Trecho de um programa sem marcas** (avança 200 milhões de instruções, aquece 50, mede 200):

```sh
./run-sniper -d <dir> <opções> --roi-script --no-cache-warming -s roi-icount:200000000:50000000:200000000 -- ...
```

**Trace (determinístico, para comparar):**

```sh
V=.claude/skills/simulation-validation/scripts
$V/replay.sh <dir> -c gainestown -c memory_organizations/nvm
$V/compare_stats.py <dir-referência> <dir>          # sai com 0 se igual
```

**SPEC CPU2017:** copie para um diretório novo o binário e as entradas do diretório de execução
(`benchspec/CPU/<benchmark>/run/run_base_<test|train|refrate>_*`), entre nele e rode o comando da última linha de
`speccmds.cmd` depois de `--`. Rodar dentro do diretório original sobrescreve as saídas do SPEC. Como referência de
duração, 200 milhões de instruções detalhadas do `519.lbm_r` levaram de 15 a 19 minutos por configuração.

## 8. Como ler os resultados

`<dir>/sim.out` traz o resumo, `<dir>/sim.stats.sqlite3` todas as estatísticas. Em Python:

```python
import sys; sys.path.insert(0, 'tools')
import sniper_lib
r = sniper_lib.get_results(resultsdir='<dir>')['results']
print(sum(r['performance_model.elapsed_time']), 'fs')
```

Os tempos das estatísticas são em **femtossegundos**.

| Estatística | Significado |
|---|---|
| `epoch.commits-<motivo>` | *commits* por motivo: `cache_set_threshold`, `cache_threshold`, `periodic_time`, `periodic_instructions`, `log_space` |
| `commit.blocks` | blocos gravados pelos *commits* |
| `commit.blocks-rewritten`, `blocks-released` | `paced`: pendentes enviados antes de uma escrita; gravados pela coerência (substituição ou invalidação), que não entram em `commit.blocks` |
| `commit.stalls`, `stall-time`, `blocks-forced` | `paced`: *commits* que esperaram a época anterior, o tempo parado e os blocos enviados nessa hora |
| `commit.total-persist-latency` | soma do tempo entre o *commit* e a persistência |
| `commit.region-waits`, `region-wait-time` | esperas por região de *log* |
| `dram.reads`, `dram.writes` | blocos lidos e escritos na NVM |
| `dram-banks.cell-writes` | linhas gravadas nas células |
| `dram-write-queue.full`, `total-read-delay` | fila cheia e atraso das leituras por ela |
| `log.records`, `log.requests` | registros; primeiras modificações (LoR) |
| `log.flushes-full`, `-checkpoint`, `-order`, `-switch`, `-conflict`, `-read`, `-end` | fechamentos do *row buffer* de *log*, por causa |
| `log.waves`, `wave-writes`, `write-buffer-full` | ondas da LoW |
| `log.total-read-delay`, `total-write-delay` | atraso causado pelo *log* |
| `predictor.epochs-lor`, `epochs-low`, `hits`, `wrong-lor`, `wrong-low`, `insertions`, `removals`, `replacements` | preditor |

## 9. Problemas conhecidos e o que não existe

**Resultados anteriores a 17/12/2026 com `nvm_banks` não valem.** Com o mapeamento `open_page`, a referência gravava uma
linha inteira da memória para cada bloco, e o `paced` parecia 35% mais rápido que ela no `519.lbm_r`. Com `xor`, essa
vantagem quase desaparece.

**Compare a LoW em ondas com cautela.** Quase toda onda é forçada pelo *buffer* de 32 entradas cheio, o que pode ser um
artefato do modelo; os números dela ainda não foram refeitos com `xor`. Ela não combina com `persist/mode=paced`.

Ainda **não existem**: pausa dos núcleos no *commit*, salvamento do contexto, recuperação, *commit* em operações de
E/S, PiCL, NVOverlay, energia e gravações do *log* nas células.

**Restrições:** uma LLC *write-back*, um diretório, um controlador de memória, um domínio de épocas; NVM como única
memória principal; sem NUCA, cache de DRAM, memória híbrida, `direct_access` ou cache perfeita.

Detalhes de implementação e limitações: [INVENTARIO.md](INVENTARIO.md).
