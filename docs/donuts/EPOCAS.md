# Esquemas de épocas dos mecanismos concorrentes

Levantamento que orientou o `EpochManager` (`IMPLEMENTATION.md`, Seção 3.2). A coluna "Lido" diz o que sustenta cada
linha: **íntegra**, **trechos** (as seções sobre épocas, no texto do artigo) ou **tese** (só o resumo do Capítulo 3 da
tese, `3-trabalhos.tex`).

## Relógio de Lamport: NVOverlay, não PiCL

- **NVOverlay** (§II-E): os contadores de época do sistema formam um relógio de Lamport. Cada domínio (um grupo de
  núcleos e sua L2) tem a sua época. Ao receber, em uma resposta de coerência, uma linha de época posterior à sua, o
  domínio encerra a atual e passa para a da linha (§III-C, §IV-B2).
- **PiCL**: um único `SystemEID`, comum a todos os núcleos. O que ele tem de simultâneo são as épocas **pendentes**: a
  varredura da cache (ACS) persiste uma época com um atraso configurável, o *ACS-gap*, de três épocas no exemplo do
  artigo.

## Mecanismos por épocas periódicas, transparentes ao software

| Mecanismo | Domínios | Fim da época | Épocas não persistidas | Sincronização | Lido |
|---|---|---|---|---|---|
| PiCL (MICRO 2018, `10.1109/MICRO.2018.00048`) | 1 | 30 M instruções; E/S força o fim | várias (*ACS-gap*; tag de 4 bits) | global | trechos |
| NVOverlay (ISCA 2021, `10.1109/ISCA52012.2021.00046`) | grupos de núcleos | 1 M escritas ou dado de época posterior | várias (tag de 16 bits) | relógio de Lamport; recupera-se a menor época persistida entre os domínios (§V-B) | íntegra |
| ThyNVM (MICRO 2015) | 1 | até 10 ms ou tabela cheia | 1: persiste enquanto a seguinte executa | global | trechos |
| JASS (arXiv 2301.11511, *preprint*) | 1 | temporizador, chamada de sistema, E/S | 1 (um bit por linha) | global, com variante de Chandy–Lamport para as mensagens em trânsito | trechos |
| NICO | 1 | 10 ms ou *buffer* cheio | 1, em segundo plano | global | tese |
| Shadow | 1 | 10 ms | 0: suspende no fim | global | tese |
| Dual-Page | 1 | 30 M ciclos | 0: suspende durante o *checkpoint* | global | tese |
| DONUTS | 1 | ocupação de linhas sujas ou *timeout* | várias | global | tese, Cap. 4 |

## Épocas delimitadas pelo software, por thread

| Mecanismo | Épocas | Dependência entre threads | Lido |
|---|---|---|---|
| LB++ (MICRO 2015, `10.1145/2830772.2830805`) | contador por núcleo, com tag de época e núcleo | registra a dependência (IDT) e divide a época para evitar *deadlock* (§3.1) | trechos |
| HOPS (ASPLOS 2017, artigo do WHISPER) | carimbo de 16 bits por thread | vetor global com a última época gravada de cada thread; a dependente espera (§6.2) | trechos |
| ASAP (HPCA 2022, `10.1109/HPCA53966.2022.00070`) | tabela de épocas por núcleo | a época só é confirmada depois da época de origem (mensagem CDR) | trechos |
| DPO, BPFS | por thread | não detalhada na tese | tese |

## Trabalhos de tolerância a falhas com épocas simultâneas

Não usam NVM, mas são referência para coordenar várias épocas.

| Mecanismo | Esquema | Lido |
|---|---|---|
| SafetyNet (ISCA 2002) | todos os nós criam o *checkpoint* pelo mesmo relógio lógico; até quatro pendentes; o ponto de recuperação avança quando todos concordam (§2.4, §3.2) | trechos |
| Rebound (ISCA 2011, `10.1145/2000064.2000083`) | os núcleos que se comunicaram desde o último *checkpoint* fazem o próximo juntos (§3) | trechos |

## Como o módulo atende a cada esquema

| Necessidade | Operação | Teste em `test_epoch.py` |
|---|---|---|
| época global | `[epoch]` padrão | `domains-default` |
| grupos de núcleos, iguais ou não, ou um por núcleo | `shared_cores`, `similar_to_level` | `domains-*` |
| várias épocas pendentes, persistidas com atraso ou em bloco | `notifyPersisted(eid)` | `scheme-picl` |
| no máximo N pendentes | `getNumPending()` antes do `commit()` | `scheme-thynvm-jass`, `scheme-safetynet` |
| relógio de Lamport | `observe(eid)` | `scheme-nvoverlay` |
| época recuperável do sistema | `EpochManager::getRecoverableEID()` | `scheme-nvoverlay`, `scheme-safetynet` |
| dependência entre épocas de domínios diferentes | `depend(origem, eid)` | `scheme-hops-asap-lb` |
| *commit* conjunto de um conjunto de domínios | `commit()` em cada um | `scheme-rebound` |
| *commit* de todos os domínios | `EpochManager::commit()` | `scheme-commit-all` |
| *commit* pedido pelas threads da cache | `commit(pedido, eid)` | `scheme-donuts-concurrent` |

**Ausência de *deadlock*.** `depend()` só aceita uma época de origem já confirmada. Toda dependência aponta então para um
*commit* anterior, e um ciclo é impossível. É o efeito da divisão de épocas do LB++: se a origem ainda executa, o
mecanismo a encerra antes.

**Fora do módulo**, por ser do mecanismo: contar escritas (NVOverlay), parar os núcleos e contabilizar essa pausa,
percorrer a cache, gravar o *log*, recuperar. O EID tem 64 bits; a reutilização de números em tags estreitas não é
modelada. `epoch.max_pending` é o número máximo de épocas pendentes observado, um dos dados para dimensionar a tag.
