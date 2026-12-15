# DONUTS no Sniper: guia de implementação para agentes de IA

Este arquivo orienta um agente de IA a implementar o DONUTS (*DON't paUse The perSistence*) no simulador Sniper. Leia-o
por inteiro antes de alterar o código. Ele define a arquitetura em componentes isolados, o contrato de cada um, a ordem
de implementação, o estado atual do código e as decisões ainda abertas.

Elaborado em 14/12/2026 a partir do Capítulo 4 da tese (`src/chapters/pt/4-donuts.tex`), de
`src/prompts/implementacao.md` e do código conferido em `donuts-nvm/donuts` (*commit* `a749219`, Sniper 8.1, sobre o
Sniper original `9ccff91`) e `donuts-nvm/donuts-old` (`76f98cb`).

Revisado em 14/12/2026 contra o Sniper 9.0 deste repositório (`7500506e`) e com as respostas do autor às decisões
R1–R5 (Seção 9.1). **Este repositório será a versão final do código.** Ele parte do Sniper 9.0 sem nenhum código do
DONUTS: as Seções 3, 4 e 8 descrevem o que existe em `a749219` e nas versões antigas, que servem de **base** a ser
portada, testada e validada, e não de código já presente aqui (Seção 10, Etapa 0).

---

## 0. Regras para o agente

1. **A especificação é o Capítulo 4.** Cada comportamento deste arquivo remete a um rótulo do capítulo (`sec:...`,
   `subsec:...`). Em caso de dúvida, leia a seção indicada. Se o capítulo e este arquivo divergirem, pare e pergunte ao
   autor.
2. **Não invente comportamento do mecanismo.** Se uma situação não estiver descrita aqui nem no Capítulo 4, não escolha
   uma solução por conta própria: marque `// TODO(AUTHOR): <pergunta>` e pergunte. Decisões de engenharia do simulador
   (nomes, estrutura de classes, testes) são suas; decisões sobre o comportamento do hardware proposto são do autor.
3. **Nome de classe não prova funcionamento.** Antes de reaproveitar algo do código existente, verifique quem o chama.
   Em `a749219`, várias classes existem e não são usadas (Seção 8).
4. **O *baseline* não muda.** Com `crash_consistency/mechanism` diferente de `donuts`, o simulador deve se comportar exatamente
   como o Sniper original. Todo desvio passa por uma fábrica ou por uma verificação de projeto.
5. **Separe três coisas:** o hardware proposto, o modelo dele no simulador e a instrumentação (estatísticas,
   *snapshots*, verificadores). A instrumentação não pode alterar a temporização.
6. **Valores numéricos são parâmetros.** Nenhuma latência, limiar ou tamanho fica fixo no código. Em particular, a
   latência de fechamento do *row buffer* de *log* (40 ns no código antigo) não tem base confiável: deixe-a configurável
   e sem valor padrão "oficial".
7. **Uma alteração por componente.** Cada componente tem testes próprios e pode ser ativado ou desativado na
   configuração.
8. **Não faça *commit* nem *push*** sem pedido do autor.

---

## 1. O mecanismo em uma página

O DONUTS garante *crash consistency* em um sistema cuja memória principal é uma NVM, sem participação do software (Cap.
4, `subsec:DonutsVisao`).

- A execução é dividida em **épocas**. Durante a execução de uma época, os blocos modificados ficam retidos na LLC.
- Quando os blocos sujos atingem um limiar, a época é **confirmada** (*commit*): os blocos sujos são enviados para
  persistência e voltam ao estado limpo **sem sair da cache**, e o EID do sistema é incrementado.
- A **persistência** da época confirmada ocorre em segundo plano, enquanto a época seguinte executa (épocas
  sobrepostas).
- A própria memória copia os valores antigos para um **banco de *log*** (PIM), na leitura (LoR) ou na escrita (LoW). O
  *Epoch Predictor* escolhe a estratégia de cada época.
- Após uma falha, a **recuperação** aplica os registros das épocas incompletas, da mais recente para a mais antiga, e o
  sistema volta ao fim da última época persistida.

### Premissas (não as altere)

- A memória principal é só NVM. Não há DRAM de apoio, baterias nem energia de reserva. Caches, *buffers* e *row buffers*
  são voláteis.
- A recuperação volta ao fim da última época persistida, e não ao instante da falha.
- O modelo de falhas cobre interrupções abruptas, como queda de energia ou travamento. *Bugs* de software estão fora do
  escopo.
- A LLC é unificada (compartilhada por todos os núcleos), *write-back*, e há um único EID do sistema: as épocas são
  globais.
- A NVM grava as células ao fechar a linha (`PRE`), como na PCM de Lee et al.

### Glossário mínimo

| Termo                                     | Significado                                                                                                |
|-------------------------------------------|------------------------------------------------------------------------------------------------------------|
| EID / *SystemEID*                         | identificador da época em execução                                                                         |
| *PersistedEID*                            | última época com todos os dados gravados nas células                                                       |
| época confirmada                          | encerrada pelo *commit*, ainda não necessariamente persistida                                              |
| registro de *log*                         | valor antigo de um bloco + metadados (endereço, EID, código de verificação)                                |
| LoR                                       | *Logging-on-Read*: registra na leitura da NVM e na primeira modificação de um bloco que já estava na cache |
| LoW                                       | *Logging-on-Write*: registra na escrita do novo valor na NVM, após o *commit*                              |
| escrita pelo canal × gravação nas células | grandezas distintas: o *log* via PIM gera a segunda sem gerar a primeira. Conte as duas separadamente      |

---

## 2. Arquitetura de componentes

### 2.1 Princípios

- **Camadas.** A infraestrutura genérica de épocas (camada 0) não conhece o DONUTS e pode ser reutilizada por outros
  mecanismos, como o PiCL. Os componentes do DONUTS (camada 1) correspondem aos seis módulos do Capítulo 4.
- **Dependência por interface.** Um componente conhece os outros apenas por interfaces abstratas, injetadas na
  construção. Nenhum componente acessa `Sim()` para obter outro componente do DONUTS, exceto a fábrica que os monta.
- **Dois canais de comunicação.**
    - **Eventos de época** (raros): *hooks* do Sniper (`HOOK_EPOCH_START`, `HOOK_EPOCH_END`, `HOOK_EPOCH_PERSISTED`,
      `HOOK_EPOCH_TIMEOUT`, `HOOK_EPOCH_TIMEOUT_INS`).
    - **Eventos por acesso** (frequentes): chamadas diretas por interface, nunca por *hooks*, por desempenho e para
      manter a temporização no fluxo da requisição.
- **Estado observável.** Cada componente registra suas próprias estatísticas com `registerStatsMetric`, com nomes
  estáveis (Seção 6).

### 2.2 Mapa

```
                      ┌────────────────────────── Camada 0: infraestrutura de épocas (genérica) ──────────────────────────┐
                      │  ProjectSelector   EpochManager/EpochCntlr   Watchdog   EpochHooks   Snapshot/Stats   NvmTiming   │
                      └───────────────────────────────────────────────────────────────────────────────────────────────────┘
                                   ▲ commit(reason, pc, core)             │ HOOK_EPOCH_*
 Núcleos ──PC──► PcTracker         │                                      ▼
                                   │
 ┌─ Módulo 1: cache (LLC) ─────────┴────────────────────────────┐   ┌─ Módulo 5: preditor ──────────┐
 │ BlockEpochTag (EID por bloco)                                │   │ EpochPredictor                │
 │ DirtyAwareReplacement (LRU-R e variantes) ─► CommitTrigger   │──►│  lookup(região) / update(...) │
 │ CacheThresholdMonitor ──────────────────────► CommitTrigger  │   │ EpochRatioCounters            │
 │ CommitEngine (seleção, M→S, coleta das privadas)             │   └──────────────┬────────────────┘
 │ FirstModificationDetector (LoR) ──► LogRequest               │                  │ estratégia da época
 └───────────────┬──────────────────────────────────────────────┘                  ▼
                 │ blocos confirmados, LogRequest, CKP           ┌─ Módulo 4: estratégias ────────┐
                 ▼                                               │ LoggingStrategy (LoR | LoW)    │
 ┌─ Módulo 2: persistência ─────────────────────┐                │ LowWaveScheduler               │
 │ EpochWriteBuffer (FIFO, EID por entrada)     │───────────────►└──────────────┬─────────────────┘
 │ PersistenceTracker (época persistida?)       │                               │ comandos
 └──────────────────────────────────────────────┘                               ▼
                                                 ┌─ Módulo 3: memória com log (no controlador e nos chips) ─┐
                                                 │ NvmCommandModel (ACT, RD, WR, PRE, LRD, LWR, LOG, CKP)   │
                                                 │ BankState (linha aberta por banco, bit de pendência)     │
                                                 │ LogRowBuffer (por rank)   LogAllocator   LogStore        │
                                                 └──────────────────────────────────────────────────────────┘
 ┌─ Módulo 6: recuperação (funcional, fora da temporização) ─┐
 │ ContextSaver   RecoveryProcedure   CrashInjector/Checker  │
 └───────────────────────────────────────────────────────────┘
```

### 2.3 Organização de diretórios proposta

Traga `common/crash_consistency/` de `a749219` e acrescente os componentes novos ao lado. A reorganização abaixo é uma
proposta: mova arquivos somente com aprovação do autor.

**Nomes de header únicos (obrigatório no 9.0).** No 9.0, todo diretório de `common/` é caminho de *include* e os headers
são resolvidos pelo nome do arquivo. Dez dos 26 headers de `a749219/common/crash_consistency/` colidem com headers do
9.0: `cache_cntlr.h`, `cache_set.h` e `cache_set_{lru,mru,nmru,nru,plru,random,round_robin,srrip}.h`. Ao portar, dê a
eles nomes próprios (por exemplo, prefixo `donuts_`) e confira com
`find common -name '*.h' -printf '%f\n' | sort | uniq -d`, que deve sair vazio.

```
common/crash_consistency/
  mechanism_type.{h,cc}        # seleção do mecanismo (existe no 9.0)
  checkpoint_reason.h          # motivos de commit (existe; ampliar)
  epoch_manager.{h,cc}         # camada 0 (existe no 9.0)
  epoch_cntlr.{h,cc}           # camada 0 (existe no 9.0)
  versioned_domain.{h,cc}      # camada 0 (existe no 9.0)
  checkpoint_reason.h          # camada 0 (existe no 9.0)
  epoch_info.{h,cc}            # camada 0 (existe)
  watchdog.{h,cc}              # camada 0 (existe no 9.0)
  snapshot/                    # instrumentação (existe)
  donuts/
    donuts_factory.{h,cc}      # NOVO: monta e injeta os componentes
    cache/                     # módulo 1 (existe em parte)
      replacement_policy/      #   LRU-R e variantes (existe)
      first_mod_detector.{h,cc}#   NOVO
    persistence/               # módulo 2 (NOVO)
      epoch_write_buffer.{h,cc}
      persistence_tracker.{h,cc}
    pim/                       # módulo 3 (NOVO; extrair LogRowBuffer de nvm/)
      nvm_command_model.{h,cc}
      bank_state.{h,cc}
      log_row_buffer.{h,cc}
      log_allocator.{h,cc}
      log_store.{h,cc}
    logging/                   # módulo 4 (NOVO; absorve log_policy.h)
      logging_strategy.h
      lor_strategy.{h,cc}
      low_strategy.{h,cc}
      low_wave_scheduler.{h,cc}
    nvm/                       # controlador da NVM (existe; passa a orquestrar pim/ e logging/)
    predictor/                 # módulo 5 (mover epoch_predictor de nvm/)
    recovery/                  # módulo 6 (NOVO; funcional)
```

---

## 3. Camada 0: infraestrutura de épocas

### 3.1 Seleção do mecanismo

- **No 9.0:** `loadMechanismType` (`mechanism_type.{h,cc}`) lê `crash_consistency/mechanism` (`none`, `donuts`) e
  `Simulator::getMechanismType()` devolve o valor. `donuts` cria o `EpochManager` e o `CommitCntlr` (4.4). Faltam o *log* e a
  pausa dos núcleos: não há recuperação e os resultados são otimistas. Um aviso diz isso a cada execução e deve sair
  quando o mecanismo estiver completo. A chave antiga `general/project_type` aborta, indicando a nova.
- **Em `a749219`:** `Project` lê `general/project_type` (`baseline`, `donuts`). As fábricas `CacheCntlr::create`,
  `DramCntlr::create` e `Cache::create` escolhem a classe pelo projeto.
- **Fazer:** concentrar toda a montagem do DONUTS em `DonutsFactory`, chamada pelas fábricas existentes. Acrescentar a
  opção de persistência síncrona (`donuts/persistence = sync | async`), usada na avaliação para comparar com a versão
  assíncrona.

### 3.2 `EpochManager` e `EpochCntlr`

**Função:** manter o *SystemEID* e o *PersistedEID*, iniciar e encerrar épocas e registrar o motivo e o PC de cada
*commit* (`subsec:DonutsCommit`). O levantamento dos esquemas de épocas que orientou o módulo está em `EPOCAS.md`.

**No 9.0:** `EpochManager` divide os núcleos em domínios, como configurado em `[epoch]`, e cria um `EpochCntlr` para cada
um. O DONUTS usa o padrão, um único domínio. `VersionedDomain` guarda o estado das épocas e não depende do simulador.
`Sim()->getEpochManager()` é nulo com `crash_consistency/mechanism = none`.

```cpp
auto& epochs = Sim()->getEpochManager()->getEpochCntlr(core_id);
epochs.commit({ CheckpointReason::CACHE_THRESHOLD, core_id, pc });  // encerra a época e inicia a próxima
epochs.notifyPersisted(eid);      // os dados das épocas até eid estão na NVM
epochs.observe(remote_eid);       // relógio de Lamport entre domínios (NVOverlay)
epochs.depend(source, eid);       // a época atual só persiste depois da época eid de source (HOPS, LB++, ASAP)
```

| Evento | Quando |
|---|---|
| `HOOK_EPOCH_START` | a época passou a ser a atual |
| `HOOK_EPOCH_TIMEOUT` | a época atual atingiu o limite de tempo ou de instruções, ou um múltiplo dele; não faz *commit* sozinho |
| `HOOK_EPOCH_END` | a época vai terminar, mas ainda é a atual |
| `HOOK_EPOCH_COMMITTED` | a época terminou; seus dados podem não estar na NVM |
| `HOOK_EPOCH_PERSISTED` | a época e todas as anteriores estão na NVM |

O argumento é um `HooksManager::Epoch*` (domínio, EID, pedido de *commit*, tempo). Em Python: `hook_epoch_start(domain,
eid, reason, time)` etc.

**Regras:**

- O *commit* não é aninhado. Pedido durante outro devolve `false` e não tem efeito; `commit(pedido, eid)` também, se `eid`
  já não for a época atual, o que evita que dois núcleos que notam o mesmo limiar encerrem duas épocas.
- Um `observe` recebido durante um *commit* não se perde: vale ao fim dele.
- Qualquer thread pode chamar o controlador, que não usa trava do simulador nem segura a sua ao chamar os *hooks*. Os
  *hooks* de um *commit* rodam na thread que o pediu, portanto podem rodar sem a trava do `ThreadManager`.
- Só uma época confirmada pode persistir, em ordem e depois das que ela exige; a violação encerra a simulação.
- Para cada época, a ordem é sempre início, prazos, fim, *commit* e persistência, mesmo com várias threads. Por isso, um
  `notifyPersisted` feito antes do fim do `HOOK_EPOCH_COMMITTED`, ou dentro dele, só vale logo depois.
- O instante registrado é o tempo global do Sniper, isto é, o da última barreira. O *commit* de uma época e o início da
  seguinte têm o mesmo instante.

**Estatísticas** (`epoch`, índice = domínio): `current_eid`, `persisted_eid`, `max_pending`, `commits-<motivo>`.

**Testes:** `testing/test_epoch.py`.

**Em `a749219`**, defeitos que o porte corrige: o *timeout* era anunciado sem dizer de qual domínio, e todos reagiriam;
`create()` nunca ativava vários domínios; a inicialização em `HOOK_APPLICATION_START` avançaria a época de novo a cada
aplicação; `HOOK_EPOCH_PERSISTED` nunca era emitido; cada *commit* acumulava *snapshots* sem limite e imprimia na tela.

**Falta:** o `EpochInfo` com *snapshot* e estratégia de *logging* (Seção 3.5 e Seção 6), que pode ser feito em um *hook* de
`HOOK_EPOCH_END`. `set_index` não entrou em `CommitRequest`, porque é próprio da cache, e a camada 0 não a conhece.

### 3.3 `Watchdog`

**Função:** a condição C de *commit* (`subsec:DonutsCondicoes`), com duração máxima da época em tempo e, opcionalmente,
em instruções.

**No 9.0:** `watchdog.{h,cc}`. `Watchdog(callback, tempo, instruções, núcleos)` chama o *callback* a cada intervalo de
tempo e/ou de instruções executadas pelos núcleos indicados (todos, se a lista for vazia). `restart()` reinicia as duas
contagens e pode ser chamado por qualquer thread (o `EpochCntlr` o chama a cada *commit*); sem ele, os prazos são
múltiplos absolutos do intervalo. A seção `[watchdog]` (`interval_time`, `interval_instructions`; 0 desativa) cria uma instância que emite `HOOK_WATCHDOG_TIME` e
`HOOK_WATCHDOG_INS`. Testes: `testing/test_watchdog.py`.

**Em `a749219`**, quatro defeitos que o porte corrige: a soma de instruções era feita em `int` e estourava em 2³¹; sem
`refresh`, o evento se repetia em toda verificação após o primeiro prazo; a contagem global de instruções era comparada
com a contagem só dos núcleos do domínio; o prazo seguinte partia do instante da detecção, o que acumulava atraso.

**Limitação conhecida:** a verificação ocorre nas barreiras de sincronização do Sniper, e a época pode ultrapassar
ligeiramente o limite. Não corrija sem pedido do autor; apenas documente.

### 3.4 `PcTracker`

**Função:** fornecer ao preditor o PC da instrução que provocou o *commit* (`subsec:DonutsPreditor`).

**Existe:** `Core::m_program_counter` guarda o último PC enviado à L1I (`i_pc`) e à L1D (`d_pc`).

**Fazer:** no *commit* provocado por uma alocação na LLC, usar o `d_pc` do núcleo que originou o acesso. No *commit*
pelo *watchdog*, usar o PC corrente no momento do *commit*. Em *multi-core*, o núcleo cujo PC é usado no *timeout* é
decisão em aberto (Seção 9); o código atual usa o núcleo 0. Exponha esse comportamento como parâmetro e marque
`TODO(AUTHOR)`.

### 3.5 `Snapshot` e estatísticas (instrumentação)

**Existe:** captura por núcleo (PC, instruções, ciclos, época) e da memória (leituras, escritas, registros, *flushes* do
*log*), com diferença entre capturas e saída JSON/YAML.

**Atenção:** o *Snapshot* **não** é o *checkpoint* do DONUTS. Não salva registradores nem dados e não participa da
recuperação. Não o use para isso.

**Fazer:** acrescentar por época os campos da Seção 6.

### 3.6 `NvmTiming`: modelo de bancos e linhas (pré-requisito)

**Estado no 9.0:** existem os modelos `constant`, `readwrite` e `normal` para NVM, com latências de leitura e de
escrita separadas, fila de escrita opcional e as quatro organizações da Figura 2.1 (`common/performance_model/nvm/`,
`common/core/memory_subsystem/hybrid/`; ver `INVENTARIO.md`). O modelo de bancos e linhas descrito abaixo **não**
existe ainda.

**Problema:** os modelos de NVM existentes (`nvm_perf_model_{constant,normal,readwrite}`) calculam a latência como
fila + transferência + acesso, **sem** bancos, linhas abertas nem localidade no *row buffer*. Sem isso, não é possível
modelar a regra "*log* antes dos dados" (`subsec:DonutsOrdem`), as ondas da LoW (`subsubsec:DonutsOndas`) nem o custo
real do fechamento do *row buffer* de *log*.

**Decisão do autor (R4): estender o modelo detalhado do Sniper 9.0**, e não escrever um modelo novo. O 9.0 já tem o
modelo `ddr` (`DramPerfModelDetailed`, `common/performance_model/dram_perf_model_detailed.{h,cc}`, selecionado em
`dram_perf_model.cc:28`), com:

- canais, *ranks*, grupos de bancos e bancos; mapeamento de endereços por página aberta, fechada ou XOR
  (`dram_address_mapping_*.h`);
- por banco, a linha aberta e uma árvore de intervalos de ocupação (`BankInfo`, `dram_perf_model_detailed.h:93-111`),
  que tolera acessos com tempos fora de ordem ("fluffy time");
- atrasos de abertura e fechamento de banco, entre comandos, de *refresh* e de fila por *rank*, grupo e canal.

**Fazer:** uma subclasse para NVM, selecionável na configuração, que mantenha o `ddr` e os demais modelos intactos e
acrescente o que falta à NVM:

- latências assimétricas: leitura e gravação nas células, com a gravação ocorrendo no fechamento da linha (`PRE`);
- um **bit de pendência** por banco, que indica se a linha aberta tem registros de *log* ainda não gravados;
- um **banco de *log* por chip**, isto é, por *rank* do ponto de vista do controlador, fora do espaço de endereçamento
  das aplicações (`subsec:DonutsModulo`);
- contadores separados de escritas pelo canal e de gravações nas células.

Antes de implementar, leia o `DramPerfModelDetailed` inteiro e o histórico dele (`git log -- <arquivo>`): o ponto de
extensão (métodos virtuais ou ganchos) ainda precisa ser escolhido, e a escolha é apresentada ao autor no plano da
Etapa 2. Os parâmetros de NVM vêm do Capítulo 5 (configuração da avaliação); valor sem fonte é pergunta ao autor.

---

## 4. Camada 1: componentes do DONUTS

Para cada componente: função, onde fica no hardware, contrato, comportamento exigido, casos-limite e estado do código.

### Módulo 1: cache (`sec:DonutsCheckpoints`)

#### 4.1 `BlockEpochTag`: EID em cada bloco

- **Hardware:** campo EID em cada bloco da LLC.
- **Existe:** `CacheBlockInfo::m_eid`, atualizado em `setCState` quando o bloco passa a `MODIFIED`. Uma asserção detecta
  a sobrescrita de um bloco sujo de época já confirmada.
- **Regra exigida** (`subsubsec:DonutsRemodificados`, definida pelo autor e pendente de validação pelos orientadores): o
  EID do bloco é gravado **também quando o bloco é lido da NVM**, e não só quando é modificado.
- **Fazer:** atualizar o EID no preenchimento da LLC a partir da NVM. Hoje isso não ocorre.
- **Caso-limite:** um valor de EID não pode ser reutilizado enquanto houver na cache blocos da época que o usou. Com EID
  de 64 bits no simulador, basta um `LOG_ASSERT` contra *overflow*. Se o autor quiser modelar um EID de poucos bits,
  pergunte.

#### 4.2 `DirtyAwareReplacement`: LRU-R e variantes

**Estado no 9.0:** implementado para as 12 políticas do simulador e usado pela LLC
(`common/crash_consistency/donuts/cache/replacement_policy/`; ver `INVENTARIO.md`). No lugar da interface proposta abaixo
como `ICommitTrigger`, a política só responde `needsCommit()`, e o `CommitCntlr` pergunta antes de inserir: o *commit*
trava todos os conjuntos e não pode começar no meio de uma inserção. O texto abaixo descreve a base 8.1.

- **Hardware:** política de substituição da LLC.
- **Regra** (`subsec:DonutsLRUR`), ao alocar um bloco:
    1. se houver via livre, usá-la;
    2. senão, se o conjunto estiver abaixo do limiar de blocos sujos, remover o bloco **limpo** menos recentemente
       usado;
    3. se o limiar foi atingido, pedir o *commit* (condição A); todos os blocos ficam limpos, e o LRU é removido.
- **Existe:** `donuts::CacheSet` (limiar por conjunto, `isValidReplacement` exclui sujos) e `donuts::CacheSetLRU`. Há
  classes para MRU, NMRU, NRU, PLRU, SRRIP, *Random* e *Round-Robin*, escritas pelo autor da tese, mas a fábrica aceita
  apenas a LRU.
- **Fazer:**
    - habilitar as demais políticas na fábrica, cada uma com testes próprios;
    - substituir a chamada direta `cntlr->checkpoint(...)` por uma interface `ICommitTrigger`, para que a política não
      dependa do controlador concreto;
    - garantir que o bloco devolvido após o *commit* seja de fato o LRU do conjunto já limpo.
- **Defeitos conhecidos, a corrigir ao portar** (`docs/donuts/INVENTARIO.md`, D1 e D2; presentes em `a749219`
  `cache_set_lru.cc` e em `donuts_7.4` `cache_set_lrur.cc`):
    - **D1:** a busca começa com `index = 0` e `max_bits = 0`; se o único bloco limpo for o MRU, nenhum candidato vence e a
      via 0 é escolhida **mesmo suja**, o que remove um bloco sujo no meio da época sem *commit*;
    - **D2:** no caminho do limiar, a via é devolvida sem `moveToMRU`, e o bloco recém-inserido sai na falta seguinte.
    - Escreva primeiro os testes que reproduzem os dois casos (a lógica transcrita está em
      `docs/donuts/evidencias/lrur_logica_extraida.cc`) e só então corrija.
- **Caso-limite:** blocos fixados (contexto do processador, Seção 4.14) contam como sujos e nunca são vítimas.

#### 4.3 `CacheThresholdMonitor`: condição B

**Estado no 9.0:** implementado em `donuts::CommitCntlr` (`findReason`, `trackState`), com contadores incrementais por conjunto
e para a cache inteira. Ver "*Commit* da época no 9.0" no `INVENTARIO.md`. As notas abaixo descrevem a base 8.1.

- **Existe:** `donuts::LastLevelCache::insertSingleLine` compara `getCapacityUsed()` com `cache_threshold` e pede o
  *commit* com `CACHE_THRESHOLD`.
- **Conferido:** `getCapacityUsed()` mede **blocos sujos / total** (`a749219` `cache.cc:240-248`; `isDirty()` é
  `MODIFIED`), como exige a condição B (`subsec:DonutsCondicoes`). Mantenha um teste que distinga sujos de válidos.
- **Fazer (desempenho, INVENTARIO D10):** a função percorre todos os conjuntos e vias **a cada inserção na LLC**.
  Substitua-a por contadores incrementais de blocos sujos, por conjunto e na cache inteira, atualizados nas transições
  limpo ↔ sujo e na remoção. Uma asserção em modo de teste compara o contador com a contagem completa.

#### 4.4 `CommitEngine`: o evento de *commit*

**Estado no 9.0:** implementado como `donuts::CommitCntlr` (`common/crash_consistency/donuts/commit_cntlr.{h,cc}`), com as
decisões do autor de 15/12/2026: estado `EXCLUSIVE` após o *commit* (R2), núcleos que não esperam as gravações, disparo
pelo limiar do conjunto, pelo da cache e pelos limites da época, e recolhimento das L1/L2 apenas contado. O protocolo, as travas, as
restrições e o que falta estão no `INVENTARIO.md`. As notas abaixo descrevem a base 8.1 e o que resta fazer.

- **Hardware:** controlador da LLC.
- **Regra** (`subsec:DonutsCommit`): marcar todos os blocos sujos para persistência, devolvê-los ao estado limpo **sem
  invalidá-los** e incrementar o EID do sistema.
- **Existe:** `donuts::CacheCntlr::checkpoint` seleciona os blocos sujos (`sequential` ou `fullest_first`, a partir do
  conjunto do evento), atualiza cada um para `SHARED` e envia `COMMIT_REQ` ao diretório.
  `DramDirectoryCntlr::processCommitFromLLC` grava o bloco na NVM **imediatamente** (`sendDataToDram`) e muda o estado
  do diretório para `SHARED`.
- **Estado do bloco após o *commit* (R2, alterada pelo autor em 15/12/2026): `EXCLUSIVE` em MESI e MESIF, `SHARED` em
  MSI**, na LLC e no diretório. As cópias das L1/L2 ficam em `SHARED`. Assim, a primeira escrita da época seguinte chega à
  LLC, mas não paga o *upgrade* no diretório. A base (`a749219`, `cache_cntlr.cc:152`) usava `SHARED` sempre.
- **Envio ao *write buffer* (R1, resposta do autor):**
    - **com *write buffer*:** os blocos sujos são enviados ao *buffer* **à medida que ele tiver entradas livres** e voltam
      a `SHARED`. Os que ainda não couberam ficam pendentes na LLC; a regra 3 de 4.6 e a parada por *buffer* cheio
      tratam deles;
    - **sem *write buffer*:** a escrita na NVM sai no próprio *commit*, e os núcleos não a esperam (autor, 15/12/2026).
    - `TODO(AUTHOR)`, a confirmar antes da Etapa 3: (b) com *write buffer*, o bloco pendente passa a
      `SHARED` já no *commit* (com uma marca de "persistência pendente") ou só quando entra no *buffer*? (c) a remoção de
      um bloco pendente pela LRU-R também força seu envio, como a modificação (regra 3)?
- **Coleta das caches privadas (`subsec:DonutsMulticore`): já existe no Sniper.** Na hierarquia do 9.0, o estado M de
  uma L1/L2 aparece também na LLC (a escrita em bloco E desce até a LLC: `cache_cntlr.cc:1670-1690`), e
  `updateCacheBlock` na LLC propaga o rebaixamento às caches privadas (`cache_cntlr.cc:2318-2320`). Selecionar os blocos
  sujos na LLC e rebaixá-los com `updateCacheBlock` cobre as privadas; um teste com dois núcleos deve demonstrá-lo.
- **Isolamento do *commit* (R5): trava global.** O Sniper trava a hierarquia apenas pelo conjunto do endereço acessado
  (`acquireStackLock` → `CacheMasterCntlr::getSetLock`, `cache_cntlr.cc:357-361`; uma `SetLock` por conjunto,
  `common/misc/setlock.h`). O *commit* de `a749219` percorre a LLC inteira sem trava, inclusive quando parte do *watchdog*.
  Decisão do autor: uma trava global de *commit*, que adquire em ordem fixa (índice crescente) as travas exclusivas de
  todos os conjuntos da LLC.
    - **Risco de *deadlock*:** o *commit* pela LRU-R começa dentro de um acesso que já detém a trava do seu conjunto.
      Se dois núcleos dispararem *commits* ao mesmo tempo, cada um terá uma trava que o outro precisa. O projeto da
      trava precisa resolver isso (por exemplo, o segundo pedido não espera: ele é satisfeito pelo *commit* em
      andamento, que trata o conjunto do segundo núcleo sem reaver sua trava) e ser apresentado ao autor no plano da
      etapa. Prova: teste com dois núcleos que disparam o limiar no mesmo intervalo, repetido sem travar.
    - Verifique, no código, se os núcleos estão parados quando o *watchdog* dispara (*hooks* periódicos nas barreiras).
      Não presuma.
- **Fazer:**
    - entregar os blocos ao `EpochWriteBuffer` (módulo 2), e não diretamente à NVM, no modo assíncrono. A gravação
      imediata corresponde ao modo síncrono;
    - modelar a **pausa do *commit***: os núcleos concluem as escritas pendentes, salvam o contexto (Seção 4.14) e
      passam juntos à nova época. A pausa não inclui gravações na NVM. Sua duração deve ser contabilizada e
      configurável;
    - na ordem do *commit*, primeiro atualizar o preditor com a época que termina e só então consultar a região da nova
      época (Seção 4.12);
    - enviar o comando `CKP` ao `EpochWriteBuffer` no *commit* (necessário à LoR, Seção 4.10).
- **Caso-limite:** `BALANCED` está declarado em `PersistencePolicy`, mas gera erro. Não o implemente sem definição do
  autor.

#### 4.5 `FirstModificationDetector` (necessário à LoR)

- **Hardware:** lógica na LLC que observa a transição limpo → modificado.
- **Regra** (`subsubsec:DonutsRemodificados`, definida pelo autor): na primeira modificação de um bloco na época,
  compare o EID do bloco com o *SystemEID*:
    - **iguais:** o bloco foi lido da NVM nesta época e já foi registrado; nada a fazer;
    - **diferentes:** o bloco está na cache desde uma época anterior; emita um `LogRequest(addr, eid)` e atualize o EID
      do bloco.
- Modificações seguintes encontram o bloco já modificado e não geram registro.
- **Protocolo (conferido no 9.0):** no Sniper, só o estado M permite escrita (`CacheState::writable()`,
  `cache_state.h`). Uma escrita em bloco E falha na L1/L2 e desce até a LLC, onde ocorre o *upgrade* silencioso E → M
  (`cache_cntlr.cc:1670-1690`, variante padrão `mesi` em `config/base.cfg:439`). Portanto, a LLC já observa a primeira
  modificação, e o detector fica na LLC **sem mensagem nova** e sem custo além do que o Sniper já cobra pela consulta à
  hierarquia. Um bloco em `SHARED` passa pelo *upgrade* no diretório, que também chega à LLC.
- **Saída:** o `LogRequest` vai ao `EpochWriteBuffer` e entra na mesma fila FIFO das escritas (Seção 4.6). Ele é
  atendido por um `LRD` com a saída desativada seguido de `LOG` (Seção 4.9).
- Só atua se a estratégia **da época em execução** for LoR.

### Módulo 2: persistência (`sec:DonutsPersistencia`)

#### 4.6 `EpochWriteBuffer`

- **Hardware:** *write buffer* convencional no controlador de memória.
- **Regras** (`subsec:DonutsOrdemBuffer`, propostas a pedido do autor e pendentes de validação):
    1. as operações sobre um mesmo bloco são atendidas em ordem de chegada (FIFO);
    2. escritas de **épocas diferentes** no mesmo endereço **não** são combinadas. Dentro da mesma época, o *coalescing*
       é permitido;
    3. se um bloco de uma época confirmada ainda não tiver sido enviado ao *buffer* e for modificado na época seguinte,
       o valor antigo é enviado antes da modificação;
    4. uma leitura de bloco presente no *buffer* é atendida pelo próprio *buffer*.
- **Entradas da fila:** `Write(addr, data, eid, policy)`, `LogRequest(addr, eid)` e `Checkpoint(eid)`. A estratégia vai
  em cada entrada porque **a estratégia acompanha a época até o fim de sua persistência** (`subsec:DonutsExemplo`).
- **Existe:** `WriteBuffer` e `NonCoalescingWriteBuffer` em `cache/write_buffer.{h,cc}` (com `eid` na entrada) e
  `WriteBufferPerfModel`. No caminho de *commit* de `a749219`, eles não são usados. O `WriteBufferPerfModel` combina
  escritas comparando só o endereço, o que viola a regra 2.
- **Buffer cheio:** se a época corrente precisar alocar e o *buffer* estiver cheio, força-se o esvaziamento (*stall*).
  Conte essas ocorrências e o tempo parado.
- **Envio dos blocos confirmados:** conforme R1 (Seção 4.4), à medida que houver entradas livres.
- **Modelo de tempo do esvaziamento (proposta de engenharia, a aprovar no plano da Etapa 3).** O Sniper não tem fila de
  eventos: cada componente devolve uma latência. Proposta: cada escrita entra no modelo da NVM com o instante em que
  sai do *buffer*; o modelo devolve o instante de conclusão, que fica guardado na entrada. A ocupação do *buffer* num
  instante *t* é o número de entradas com conclusão posterior a *t*; a parada por *buffer* cheio espera a conclusão
  mais próxima. O `PersistenceTracker` compara o instante corrente com a conclusão da última escrita da época e é
  verificado nos *hooks* periódicos, como o *watchdog*. Os acessos chegam fora de ordem no tempo: a lógica não pode
  supor instantes crescentes.
- **Tamanho:** configurável (`perf_model/nvm/write_buffer/size`).

#### 4.7 `PersistenceTracker`

- **Função:** saber quando **todos** os dados de uma época estão gravados **nas células**, e não apenas enviados.
- **Regra** (`subsec:DonutsEstado` e `subsubsec:DonutsOndas`): a época é persistida quando o *log* e todas as linhas de
  dados que ela escreveu foram fechados. Só então se grava a marca de época persistida (ponteiro ou registro de
  conclusão, conforme a decisão Q1 da Seção 9) e se chama `IEpochControl::notifyPersisted`.
- **Restrição:** as épocas são persistidas uma após a outra, em ordem de EID.

### Módulo 3: memória com *log* (`sec:DonutsPIM`)

#### 4.8 `NvmCommandModel` e `BankState`

- **Comandos** (`subsec:DonutsComandos`):

| Comando         | Efeito no modelo                                                        |
|-----------------|-------------------------------------------------------------------------|
| `ACT`           | abre a linha no banco; tRCD                                             |
| `RD` / `WR`     | lê / escreve na linha aberta                                            |
| `LRD`           | como `RD`, e copia o bloco para o *row buffer* de *log*                 |
| `LRD` sem saída | copia para o *log* sem transferir pelo canal (LoR, bloco já na cache)   |
| `LWR`           | copia o valor antigo para o *log* e escreve o novo na linha aberta      |
| `LOG`           | completa o registro com os metadados                                    |
| `CKP`           | grava nas células os registros pendentes no *row buffer* de *log*       |
| `PRE`           | fecha a linha e grava as células; no banco de *log*, grava os registros |

- **Regra de ordenação invariável** (`subsec:DonutsOrdem`): *o registro deve ser gravado nas células antes que o novo
  valor substitua o antigo.* No modelo: um `PRE` em banco de dados cujo bit de pendência esteja ativo exige, antes, o
  `PRE` do banco de *log*. Ao fechar o *log*, todos os bits de pendência são desativados.
- **Contabilização:** os comandos de *log* não ocupam o canal de dados. As gravações do *log* nas células e a ocupação
  dos bancos de *log* devem ser contadas.

#### 4.9 `LogRowBuffer`

- **Hardware:** *row buffer* do banco de *log*, mantido aberto para acumular registros (`subsec:DonutsCusto`).
- **Gravação nas células:** quando enche, no `CKP` ou quando a regra de ordenação exige (Seção 4.8).
- **Existe:** `donuts::LogRowBuffer` (capacidade, `insertion_latency`, `flush_latency`, contador de *flushes*). Em
  `a749219`, é criado mas não usado. Em `donuts_7.4`, a gravação no *commit* é contada sem latência, ao contrário do
  artigo da CCPE: não reproduza esse comportamento sem consultar o autor.
- **Fazer:** um *row buffer* de *log* por *rank*, ligado ao `BankState`. A latência de fechamento é um parâmetro (regra
  6 da Seção 0).

#### 4.10 `LogAllocator` e `LogStore`

- **Posição do registro** (`subsec:DonutsComandos`, escolha delegada pelo autor e pendente de validação): o controlador
  mantém a próxima posição livre do *log* em um registrador por *rank*, avança-a a cada registro e calcula a linha e a
  coluna no banco de *log*. Não implemente "auto-incremento" no chip.
- **Formato do registro:** endereço físico, EID, código de verificação e valor antigo. O número de sequência é uma
  proposta ainda não aprovada (Q1).
- **Organização do *log*:** decisão em aberto (Q1). Implemente `LogStore` atrás de uma interface que aceite as duas
  variantes:

```cpp
class ILogStore {
public:
    virtual LogSlot allocate(UInt64 eid) = 0;            // próxima posição; pode pedir commit antecipado
    virtual void write(const LogRecord&, LogSlot) = 0;   // modelo funcional (opcional)
    virtual void markPersisted(UInt64 eid) = 0;          // libera espaço do log
    virtual bool nearlyFull() const = 0;                 // dispara CommitRequest{LOG_SPACE}
    virtual std::vector<LogRecord> recordsAfter(UInt64 persisted_eid) const = 0; // recuperação
};
// Variante A (Cap. 4 atual, subsec:DonutsRegioes): regiões por época usadas em círculo;
//   uma região só é reutilizada após sua época persistir; o commit espera se não houver região livre.
// Variante B (rascunho bkp/recovery-v3.tex, decisão do autor de 13/12/2026): log único circular compartilhado,
//   EID em cada registro, registro de conclusão da época e contexto do processador no próprio log.
```

- **Caso-limite:** se o *log* estiver prestes a se esgotar, o *commit* da época em execução é antecipado
  (`subsec:DonutsRegioes`).

### Módulo 4: estratégias de *logging* (`sec:DonutsEstrategias`)

#### 4.11 `LoggingStrategy`, `LorStrategy` e `LowStrategy`

```cpp
class ILoggingStrategy {
public:
    // Leitura de um bloco da NVM para a LLC. Retorna o comando a usar: RD ou LRD.
    virtual NvmCmd onNvmRead(IntPtr addr, UInt64 eid) = 0;
    // Primeira modificação de bloco com EID antigo (FirstModificationDetector). Retorna se gera LogRequest.
    virtual bool onFirstModification(IntPtr addr, UInt64 block_eid, UInt64 system_eid) = 0;
    // Escrita de um bloco confirmado na NVM. Retorna WR ou LWR.
    virtual NvmCmd onNvmWrite(IntPtr addr, UInt64 eid) = 0;
    virtual LoggingPolicy type() const = 0;
};
```

| Evento                                       | LoR (`subsec:DonutsLoR`)                                                                             | LoW (`subsec:DonutsLoW`)     |
|----------------------------------------------|------------------------------------------------------------------------------------------------------|------------------------------|
| leitura da NVM                               | `LRD` + `LOG`                                                                                        | `RD`                         |
| primeira modificação de bloco com EID antigo | `LogRequest` → `LRD` sem saída + `LOG`                                                               | nada                         |
| escrita após o *commit*                      | `WR` (o registro já existe)                                                                          | `LWR` + `LOG`                |
| ordem *log* → dado                           | garantida pela FIFO do *write buffer*: escrita da época anterior, `LogRequest`, `CKP` e escrita nova | garantida pelas ondas (4.12) |

- **Existe:** `LogPolicy::Type` (`disabled`, `lor`, `low`, `hybrid`, `cmd`). LoR e LoW operam no código antigo
  (`donuts_7.4`, `donuts-old::NvmCntlrDonuts`). Em `a749219`, `donuts::NvmCntlr` apenas repassa as chamadas.
- **Atenção:** nos experimentos publicados, a LoR registrava só os blocos lidos da NVM. A regra da primeira modificação
  (4.5) é nova e muda a contagem de registros.
- **`cmd`:** existe no `enum`, mas não está descrito no Capítulo 4. Não implemente sem definição do autor.

#### 4.12 `LowWaveScheduler`: escritas em ondas

Decisão do autor (14/12/2026) para a nova versão; ainda não está implementada em nenhum repositório
(`subsubsec:DonutsOndas`).

- Uma onda reúne escritas em **no máximo uma linha por banco**.
- Passos de cada onda:
    1. escolher no `EpochWriteBuffer` as escritas da onda e enviá-las com `LWR`;
    2. quando as escritas restantes exigirem outra linha em um banco já usado pela onda, fechar o banco de *log*
       (`PRE`), o que grava os registros de todos os bancos;
    3. fechar as linhas de dados, cada uma quando seu banco precisar abrir outra, e iniciar a onda seguinte.
- A reordenação ocorre **somente entre escritas da mesma época**. Operações de épocas diferentes sobre o mesmo bloco
  seguem a ordem de chegada.
- Antecipam o fechamento do *log*: o *row buffer* de *log* cheio e uma **leitura** em outra linha de um banco cujo bit
  de pendência esteja ativo.
- Ao fim da última onda, o *log* e todas as linhas são fechados, e só então a época é persistida (4.7).
- Os resultados publicados da LoW não incluem esse custo de ordenação. Os novos resultados devem permitir comparar as
  duas versões: mantenha um parâmetro `perf_model/nvm/low/waves = true|false`.

### Módulo 5: *Epoch Predictor* (`sec:DonutsHibrida`)

#### 4.13 `EpochPredictor` e `EpochRatioCounters`

- **Hardware:** pequena cache associativa no controlador de memória que guarda **somente** regiões, sem dados.
- **Regras** (definições do autor):
    - a região é formada pelos bits mais significativos do PC (`region_size` define quantos bits descartar);
    - região **ausente**: LoW (padrão); **presente**: LoR;
    - a região consultada é a do PC da instrução que provocou o *commit* anterior, ponto em que a nova época começa;
    - no *commit*, mede-se a **proporção = blocos modificados / blocos lidos da NVM** na época que termina. "Blocos
      lidos" inclui os blocos modificados que já estavam na cache sem nova leitura, isto é, os que a LoR teria de
      registrar. A contagem é feita **mesmo quando a época usou LoW**;
    - se a proporção atingir o limiar, a região é inserida; senão, é removida, caso esteja na cache;
    - o *commit* por *watchdog* segue a mesma lógica;
    - ordem no *commit*: **atualizar** a região da época que termina e depois **consultar** a da nova época.
- **Medição em hardware** (proposta a pedido do autor, pendente de validação): a contagem de blocos sujos que a LLC já
  mantém, um contador de leituras zerado a cada época, um registrador com a região corrente e um comparador. Com limiar
  fracionário (1/2, 1/4), a comparação é feita com deslocamento de bits, sem divisão. Limiar inicial sugerido: 1/2, a
  calibrar.
- **Existe:** `EpochPredictorCache` (reaproveita `Cache` do Sniper) e `EpochPredictor` com `predict`,
  `predictNext(addr, write_amplification)` e `update`. Ele é criado no `donuts::NvmCntlr`, mas nunca consultado. O nome
  `write_amplification` no código não corresponde ao conceito do Capítulo 2: renomeie para `modified_ratio`.
- **Parâmetros:** `perf_model/epoch_predictor/{size, associativity, replacement_policy, region_size, default_mode}`;
  acrescentar `ratio_threshold`.
- **Integração:** o preditor não altera o momento do *commit*. Ele só define a estratégia que o `CommitEngine` atribui à
  nova época, e essa estratégia vale para a época inteira, inclusive para sua persistência.

### Módulo 6: recuperação (`sec:DonutsRecuperacao`)

A recuperação ocorre após uma falha e não faz parte da temporização da execução normal. No simulador, ela é
**funcional**: serve para verificar que o mecanismo implementado é recuperável. Nenhuma versão do código a implementa.

#### 4.14 `ContextSaver`

- **Regra no Capítulo 4** (`subsec:DonutsContexto`, proposta a pedido do autor): no *commit*, durante a pausa, o
  hardware grava o contexto de cada núcleo (PC e registradores) por meio da cache, ainda na época que se encerra. Os
  blocos de contexto ficam fixados na LLC, contam como sujos para a LRU-R e nunca são vítimas.
- **Divergência:** o Capítulo 4 usa um endereço fixo por núcleo; o rascunho `recovery-v3` coloca o contexto no próprio
  *log*. Veja Q1.
- **No simulador:** modele o custo (blocos ocupados na LLC e escritas no *commit*). O conteúdo dos registradores só é
  necessário no verificador funcional.

#### 4.15 `RecoveryProcedure` e `CrashInjector`

- **Procedimento** (`subsec:DonutsProcedimento`):
    1. identificar a última época persistida;
    2. selecionar os registros com EID posterior a ela;
    3. descartar os registros com código de verificação inválido;
    4. gravar os valores antigos nos endereços originais, **da época mais recente para a mais antiga**;
    5. restaurar o contexto.
- **Idempotência:** se outra falha ocorrer durante a recuperação, o procedimento recomeça e produz o mesmo resultado.
- **Verificador:** implemente um modo de verificação que mantenha uma memória "sombra" com versões por bloco (EID da
  última escrita), injete uma falha em instantes escolhidos (durante a execução, o *commit* ou a persistência), descarte
  caches, *buffers* e *row buffers*, aplique `RecoveryProcedure` e compare o resultado com o estado esperado ao fim da
  época persistida. O modelo de referência é `scripts/verificar_recuperacao.py` do repositório da tese
  (`.refs/kleberkruger__tese-doutorado/scripts/`).
- **Dados (conferido):** os `data_buf` do Sniper só carregam valores com a injeção de falhas ligada
  (`cache_set.cc:28`, `dram_cntlr.cc` em `getDataFromDram`). O verificador compara **versões** (EID e sequência por
  bloco) num estado-sombra, e não valores.

### Extensões (`sec:DonutsExtensoes`)

- **Multi-core:** coberto em 4.4 (coleta das privadas e pausa). O DONUTS não pressupõe programas sem condições de
  corrida.
- **Entrada e saída:** instruções de barreira de E/S antecipam o *commit* (`CheckpointReason::IO_BARRIER`), e a operação
  só é liberada após a persistência da época. Como identificar essas instruções no Sniper é uma decisão em aberto:
  pergunte.
- **Dois *row buffers* por banco** (`subsec:DonutsDoisBuffers`): extensão opcional
  (`perf_model/nvm/row_buffers_per_bank = 1|2`). No máximo um dos dois guarda linha com registros pendentes. A
  configuração principal usa 1.

---

## 5. Fluxos de integração

Os passos devem aparecer nesta ordem no código. Cada seta é uma chamada de interface, e não um *hook*, salvo indicação.

### 5.1 Leitura de um bloco da NVM (falta na LLC)

1. A LLC pede o bloco → diretório → `donuts::NvmCntlr::getDataFromNvm`.
2. Se o bloco estiver no `EpochWriteBuffer`, o *buffer* o fornece.
3. Senão, `strategy(eid).onNvmRead` devolve `RD` ou `LRD`; `NvmCommandModel` calcula a latência (`ACT` se necessário).
4. Com `LRD`: `LogAllocator.allocate` → `LogRowBuffer.insert`; se o *buffer* encher, fechamento do *log*.
5. `EpochRatioCounters.reads++` (sempre, qualquer que seja a estratégia).
6. A LLC instala o bloco com EID = *SystemEID* (4.1).

### 5.2 Primeira modificação de um bloco

1. A transição limpo → modificado chega à LLC (no Sniper, a escrita em E ou S já desce até a LLC, 4.5).
2. `FirstModificationDetector`: se EID do bloco ≠ *SystemEID*, `EpochRatioCounters.reads++` e, se a estratégia da época
   for LoR, `LogRequest` no `EpochWriteBuffer`.
3. EID do bloco ← *SystemEID*.

### 5.3 *Commit*

1. Gatilho: `DirtyAwareReplacement` (A), `CacheThresholdMonitor` (B), `Watchdog` (C, via *hook*), barreira de E/S ou
   falta de espaço no *log*.
2. `IEpochControl::requestCommit(CommitRequest)` (ignora pedidos reentrantes).
3. Pausa: coleta das caches privadas e salvamento do contexto (4.4, 4.14).
4. `CommitEngine`: seleciona os blocos sujos, os torna limpos e os enfileira como `Write(addr, data, eid, policy)`;
   enfileira `Checkpoint(eid)`.
5. `EpochPredictor.update(região da época, modified / reads)`; zera os contadores.
6. `EpochCntlr`: grava `EpochInfo` (motivo, PC, estratégia, contadores), *snapshot*, `HOOK_EPOCH_END`,
   `Watchdog.refresh`, *SystemEID*++, `HOOK_EPOCH_START`.
7. `EpochPredictor.lookup(região do PC do gatilho)` → estratégia da nova época.

### 5.4 Persistência de uma época

1. O `EpochWriteBuffer` drena as entradas em segundo plano, em FIFO por bloco.
2. `Write` com estratégia LoW: `LowWaveScheduler` agrupa as escritas em ondas, com `LWR` e fechamento do *log* antes das
   linhas. Com LoR: `WR`.
3. `LogRequest`: `LRD` sem saída + `LOG`. `Checkpoint`: `CKP`.
4. `PersistenceTracker` observa o fechamento de todas as linhas e do *log* da época → marca de época persistida →
   `notifyPersisted(eid)` → `HOOK_EPOCH_PERSISTED` → `LogStore.markPersisted(eid)`.

### 5.5 Cenário de referência para testes

Use o exemplo do Capítulo 4 (`subsec:DonutsTresEpocas`, `tab:DonutsIntegracao`): blocos $A$ e $B$ com $x$ e $p$; época 1
(região $r_1$, LoW) altera $A \to y$; época 2 ($r_1$, LoR) altera $A \to z$ e $B \to q$; época 3 ($r_2$, LoW)
altera $A \to w$. Limiar do preditor de 50%. O estado esperado ao fim de cada passo, e após uma falha em cada passo,
está na tabela do capítulo. Transforme-a em um teste de integração.

---

## 6. Estatísticas exigidas (Capítulo 5)

Registre-as com `registerStatsMetric`. Os nomes são sugestão; mantenha-os estáveis depois de escolhidos.

| Grupo        | Métricas                                                                                                                                                                   |
|--------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| épocas       | número de épocas; duração (tempo, instruções) por época; motivo do *commit*; estratégia por época; PC/região do gatilho                                                    |
| cache        | blocos sujos no *commit*; blocos fixados; vítimas recusadas por estarem sujas                                                                                              |
| persistência | escritas de dados na NVM; *stalls* por *write buffer* cheio (contagem e tempo); tempo entre *commit* e persistência; *commits* que esperaram a época anterior              |
| *log*        | registros criados (LoR na leitura, LoR na primeira modificação, LoW); fechamentos do *row buffer* de *log* (por cheio, `CKP`, ordenação, leitura na onda); ondas por época |
| memória      | **escritas pelo canal** e **gravações nas células**, separadas, para dados e para *log*; leituras; uso de largura de banda; ativações e fechamentos de linha               |
| preditor     | consultas, acertos, erros (LoR quando devia LoW e o inverso), inserções, remoções, substituições                                                                           |
| pausa        | ciclos gastos na pausa do *commit* por núcleo                                                                                                                              |
| energia      | contagens por comando e por tipo de gravação, para o modelo de energia                                                                                                     |

---

## 7. Configuração

Chaves já existentes (`config/donuts.cfg` e `base.cfg` em `a749219`), mantidas:

```ini
[crash_consistency]
mechanism = donuts                    # none | donuts (antes: general/project_type)

[epoch]
max_interval_time = ...               # ns; 0 desativa
max_interval_instructions = ...       # 0 desativa

[perf_model/l3_cache]                 # a LLC
replacement_policy = lru              # LRU-R quando mechanism = donuts
cache_set_threshold = 1.0             # condição A
cache_threshold = 0.75                # condição B
persistence_policy = sequential       # sequential | fullest_first

[perf_model/nvm]
log_policy = hybrid                   # disabled | lor | low | hybrid

[perf_model/nvm/log_row_buffer]
size = 4096
insertion_latency = ...
flush_latency = ...                   # não usar 40 ns como valor de referência

[perf_model/epoch_predictor]
size = ...
associativity = ...
replacement_policy = lru
region_size = ...
default_mode = low
```

No 9.0, a memória principal é escolhida por `perf_model/dram/technology` e as latências ficam em
`[perf_model/<technology>]`; as chaves `perf_model/nvm/*` acima continuam válidas para o *log*.

Chaves novas propostas: `donuts/persistence = sync|async`, `perf_model/nvm/write_buffer/size`,
o tipo do modelo de NVM derivado do `ddr` (nome a definir na Etapa 2), os parâmetros de temporização por comando, `perf_model/nvm/low/waves`,
`perf_model/nvm/row_buffers_per_bank`, `perf_model/epoch_predictor/ratio_threshold`, `donuts/commit_pause_cycles`,
`donuts/log/organization = regions|shared` (Q1), `donuts/verify_recovery = true|false`.

O `donuts.cfg` de `a749219` é de teste (`# FOR TEST!!!`, caches de 1 a 4 KB, *timeout* de 50 µs). Na configuração dos
trabalhos publicados, o limiar do conjunto era de 100%, o da cache de 75% e o *timeout* de 50 ms
(`subsec:DonutsCondicoes`). Não confunda as duas.

---

## 8. Estado atual do código (conferido em 14/12/2026)

A tabela descreve a **base** a portar (`a749219` e versões antigas). Neste repositório (Sniper 9.0), nenhum desses
componentes existe ainda: todos passam pela Etapa 0 (Seção 10).

| Componente                               | `a749219` (8.1)                                              | Código antigo                                 | Ação                                             |
|------------------------------------------|--------------------------------------------------------------|-----------------------------------------------|--------------------------------------------------|
| Seleção do projeto e fábricas            | operante                                                     | —                                             | manter; montar via `DonutsFactory`               |
| `EpochManager`/`EpochCntlr`              | operante; sem *PersistedEID*; estratégia fixa em `EpochInfo` | `EpochManager` mais simples em 7.4            | completar (3.2)                                  |
| *Hooks* de época                         | `START`, `END`, `TIMEOUT(_INS)` emitidos; `PERSISTED` não    | —                                             | emitir `PERSISTED`                               |
| *Watchdog*                               | operante                                                     | —                                             | manter                                           |
| PC por núcleo                            | operante (`i_pc`, `d_pc`)                                    | —                                             | usar no *commit*                                 |
| EID por bloco                            | só na modificação                                            | —                                             | acrescentar na leitura (4.1)                     |
| LRU-R                                    | opera, **com os defeitos D1 e D2** (4.2)                     | 7.4, `donuts-hybrid`                          | interface `ICommitTrigger`                       |
| Outras políticas                         | classes prontas, rejeitadas pela fábrica                     | —                                             | habilitar e testar                               |
| Limiar da cache                          | operante; mede blocos sujos; varre a LLC a cada inserção     | —                                             | contadores incrementais (4.3)                    |
| *Commit* na LLC e `COMMIT_REQ`           | operante, **síncrono**, sem trava entre núcleos (4.4)        | `COMMIT`/`PERSIST` em `donuts-old`            | assíncrono via `EpochWriteBuffer`                |
| *Write buffer*                           | classes existem; não ligadas; *coalescing* ignora a época    | componente em `donuts-old`; aproximado em 7.4 | 4.6                                              |
| Modelos NVM                              | três modelos sem bancos/linhas                               | —                                             | estender o `ddr` do 9.0 (3.6, R4)                |
| Comandos PIM, bit de pendência           | ausentes                                                     | —                                             | 4.8                                              |
| `LogRowBuffer`                           | criado, não usado                                            | usado em 7.4 e `donuts-old`                   | 4.9                                              |
| LoR / LoW                                | não integradas                                               | operantes em 7.4 e `donuts-old`               | 4.11; portar com a regra da primeira modificação |
| LoW em ondas                             | ausente                                                      | ausente                                       | 4.12                                             |
| *Epoch Predictor*                        | estrutura pronta, não consultada                             | esboço aleatório em `donuts-old`              | 4.13                                             |
| Pausa do *commit*, contexto, recuperação | ausentes                                                     | ausentes                                      | 4.4, 4.14, 4.15                                  |
| *Snapshot*                               | operante (instrumentação)                                    | —                                             | ampliar campos                                   |
| Depuração                                | muitos `printf` no caminho de *commit*                       | —                                             | retirar                                          |

Repositórios de apoio: `kleberkruger/donuts_7.4` (versão dos artigos), `donuts-nvm/donuts-old` (controlador da NVM com
LoR, LoW e *row buffer* de *log*), `donuts-nvm/donuts-hybrid` (LRU-R; sem preditor, apesar do nome) e
`donuts-nvm/donuts` (reescrita modular). **Este repositório (`donuts-nvm/donuts-ai`) será a versão final (R3).**
As versões antigas são a base: o que vier delas só é aceito depois de portado, testado e validado aqui.

---

## 9. Decisões em aberto

Implemente de modo que cada uma seja um parâmetro ou uma interface, e pergunte ao autor antes de fixá-la.

| #  | Decisão                                                                                | Opções conhecidas                                                                                                                                                                                                                                                                                                                                                                                                                                  |
|----|----------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| Q1 | Organização do *log* e da marca de época persistida                                    | (A) regiões por época, ponteiro atômico e contexto em endereço fixo (Cap. 4 atual); (B) *log* único circular, registro de conclusão e contexto no *log* (rascunho `recovery-v3`, decisão do autor de 13/12/2026, ainda não levada ao Cap. 4). Na B, há quatro cuidados propostos e não aprovados: reservar espaço no *commit* LoW, gravação parcial da linha de *log*, fechar linhas de dados antes do registro de conclusão e número de sequência |
| Q2 | Latência de fechamento do *row buffer* de *log*                                        | 40 ns (estimativa fraca do autor); 240 ns proposto (não aprovado), com sensibilidade em 150 e 380 ns                                                                                                                                                                                                                                                                                                                                               |
| Q3 | Limiar e dimensões do preditor                                                         | limiar inicial sugerido de 1/2; demais valores pela análise de sensibilidade                                                                                                                                                                                                                                                                                                                                                                       |
| Q4 | PC usado no *commit* por *timeout* em *multi-core*                                     | núcleo 0 (código atual); cada núcleo consulta e a maioria decide (proposta em discussão)                                                                                                                                                                                                                                                                                                                                                           |
| Q5 | Registros LoW (persistência) e LoR (execução) disputando o mesmo *row buffer* de *log* | um *buffer* por região; LoR espera o fim da persistência; aceitar o custo                                                                                                                                                                                                                                                                                                                                                                          |
| Q6 | ~~Notificação E → M à LLC e seu custo~~ **resolvida pelo código**                      | no Sniper 9.0, a escrita em bloco E já desce até a LLC e o *upgrade* ocorre lá (`cache_cntlr.cc:1670-1690`); não há mensagem nova a modelar (4.5)                                                                                                                                                                                                                                                                                                      |
| Q7 | Identificação das barreiras de E/S no Sniper                                           | a definir                                                                                                                                                                                                                                                                                                                                                                                                                                          |
| Q8 | Duração da pausa do *commit*                                                           | parâmetro fixo; derivada do esvaziamento das privadas                                                                                                                                                                                                                                                                                                                                                                                              |

Várias regras das Seções 4.1, 4.5, 4.6, 4.10, 4.13 e 4.14 foram definidas pelo autor depois dos artigos e aguardam
validação dos orientadores. Implemente-as como descritas, mas sem as apresentar como resultados publicados.

### 9.1 Decisões já tomadas pelo autor (14/12/2026)

| #  | Decisão                                                   | Resposta                                                                                         | Onde      |
|----|-----------------------------------------------------------|--------------------------------------------------------------------------------------------------|-----------|
| R1 | Envio dos blocos confirmados ao *write buffer*            | à medida que houver entradas livres; sem *write buffer*, a escrita sai no *commit* (detalhes a confirmar em 4.4) | 4.4, 4.6  |
| R2 | Estado do bloco após o *commit*                           | `EXCLUSIVE` em MESI/MESIF, `SHARED` em MSI (15/12/2026; antes, `SHARED`)                         | 4.4       |
| R3 | Base do código                                            | este repositório é a versão final; as versões antigas são a base a portar, testar e validar      | 8, 10     |
| R4 | Modelo de tempo da NVM                                    | estender o modelo `ddr` do Sniper 9.0 com o que falta à NVM                                      | 3.6       |
| R5 | Isolamento do *commit* entre núcleos                      | trava global que adquire, em ordem fixa, as travas de todos os conjuntos da LLC                  | 4.4       |

---

## 10. Ordem de implementação e critérios de aceitação

Implemente em etapas. Cada etapa compila, passa nos testes anteriores e mantém o *baseline* idêntico
(`compare_stats.py` sai com 0 com o DONUTS desligado). Antes de cada etapa, apresente o plano ao autor e aguarde a
aprovação.

| Etapa | Entrega                                                                                                      | Aceitação                                                                                                                 |
|-------|--------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------------|
| 0     | Porte da infraestrutura de `a749219` para o 9.0: seleção do projeto e fábricas, `EpochManager`/`EpochCntlr`, *Watchdog*, *hooks* de época, LLC e controlador DONUTS, LRU-R, *Snapshot*, `donuts.cfg`; *hooks* adaptados à API de ponteiro de função (`hooks_manager.h:67,107`), `is_metadata` nas chamadas à memória (`dram_cntlr_interface.h:41-42`), headers com nomes únicos (2.3) | *baseline* idêntico; nenhum header duplicado; com `mechanism = donuts`, um microprograma com padrão de acesso conhecido produz o número de *commits* calculado à mão, por motivo |
| 1     | Correções e limpeza: D1 e D2 da LRU-R (testes primeiro), contadores incrementais de sujos (4.3), trava global de *commit* (4.4, R5), retirar `printf`, emitir `HOOK_EPOCH_PERSISTED` no modo síncrono, `EpochInfo` com a estratégia real | testes de D1 e D2 falham antes e passam depois; nenhuma remoção de bloco sujo fora do *commit* (asserção); contador = contagem completa (asserção de teste); dois núcleos disparando *commits* juntos não travam; *baseline* idêntico |
| 2     | Modelo de NVM como extensão do `ddr` do 9.0 (3.6, R4)                                                        | testes unitários de latência por sequência de comandos; `ddr` e demais modelos com estatísticas idênticas às de antes      |
| 3     | `EpochWriteBuffer` e `PersistenceTracker`; modo assíncrono (R1)                                              | testes das quatro regras de 4.6; épocas persistidas em ordem de EID; *PersistedEID* ≤ *SystemEID* − 1. Um limite para *SystemEID* − *PersistedEID* não está na tese: só com a decisão Q1 |
| 4     | EID na leitura e `FirstModificationDetector` (na LLC; sem mensagem nova, 4.5)                                | teste: bloco lido e escrito na mesma época gera 1 registro; bloco que atravessa a época gera 1 registro na época seguinte |
| 5     | Comandos PIM, `LogRowBuffer`, `LogAllocator` e `LogStore` (Q1 por parâmetro)                                 | nenhum `PRE` de linha com bit de pendência antes do `PRE` do *log* (asserção)                                             |
| 6     | `LorStrategy` e `LowStrategy`                                                                                | contagens de registros conferidas à mão em microprogramas; LoR ≥ LoW em registros                                         |
| 7     | `LowWaveScheduler`                                                                                           | no máximo uma linha por banco por onda; reordenação só dentro da época (asserções)                                        |
| 8     | `EpochPredictor` integrado e contadores                                                                      | reproduz `tab:DonutsExemplo` com um programa sintético de duas regiões                                                    |
| 9     | Pausa do *commit* e `ContextSaver` (a coleta das privadas já ocorre via `updateCacheBlock`, 4.4)             | teste *multi-core* com dois núcleos: nenhuma cópia privada em M após o *commit*; blocos de contexto nunca removidos        |
| 10    | `RecoveryProcedure` e `CrashInjector`                                                                        | reproduz `tab:DonutsIntegracao` e as falhas de `subsec:DonutsFalhas`; nenhuma divergência em injeções aleatórias          |
| 11    | Políticas de substituição restantes e extensões (E/S, dois *row buffers*)                                    | testes por política; extensões desativadas por padrão                                                                     |

### Invariantes para verificar com `LOG_ASSERT_ERROR` em toda execução de *debug*

1. Todo bloco modificado em uma época tem seu valor antigo registrado antes de ser sobrescrito nas células.
2. Nenhuma linha de dados com registros pendentes é fechada antes do *log*.
3. Escritas de épocas diferentes no mesmo endereço nunca são combinadas e chegam à NVM em ordem de EID.
4. As épocas são persistidas em ordem crescente de EID.
5. Nenhum espaço de *log* de uma época não persistida é reutilizado.
6. Um bloco sujo nunca é escolhido como vítima pela política DONUTS.
7. A estratégia aplicada às escritas de uma época é a que foi atribuída a ela no início.
8. Todos os núcleos mudam de época no mesmo ponto: nenhum acesso de um núcleo na época *n* + 1 ocorre antes do fim do
   *commit* da época *n* (`sec:DonutsGarantias`, `subsec:DonutsMulticore`).
9. Nenhum dado sai do sistema antes que sua época seja persistida (`subsec:DonutsES`; só com a extensão de E/S).
10. Os contadores incrementais de blocos sujos (por conjunto e total) são iguais à contagem completa (modo de teste).

---

## 11. Ao terminar cada etapa, relate ao autor

- o que mudou, com arquivos e classes;
- o que foi testado e o resultado, com a saída dos testes;
- o que ficou como `TODO(AUTHOR)`;
- qualquer divergência encontrada entre este arquivo, o Capítulo 4 e o código.
