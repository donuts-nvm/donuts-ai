---
paths:
  - "common/**"
  - "include/**"
  - "config/**"
---

# C++ do simulador (C++20 em `sniper_base`, C++17 nas ferramentas Pin; GCC 14; `-Wall -Wextra`; asserts ativos)

## APIs e semântica do Sniper (confira a assinatura no código antes de usar)
- Tempo simulado: `SubsecondTime` (fs, `UInt64`, `common/misc/subsecond_time.h`); ciclos:
  `ComponentLatency`. Subtrair um tempo maior dá a volta (*wrap*). Nunca use `double` nem ns inteiros
  para tempo simulado.
- Componentes **devolvem latência**; não esperam. Acessos chegam fora da ordem do tempo simulado
  ("fluffy time", `https://snipersim.org/w/Causality`): filas e recursos compartilhados usam `QueueModel`.
- Coerência: `ShmemMsg` entre `cache_cntlr.cc` e `DramDirectoryCntlr`. Uma mensagem nova exige o tipo em
  `shmem_msg.h`, o tratamento no diretório e o estado da linha atualizado nos dois lados.
- Memória: `DramCntlrInterface` (`getDataFromDram`/`putDataToDram`, com `is_metadata`); modelos de tempo
  pela fábrica `DramPerfModel::createDramPerfModel(type, suffix)`; CXL/NUMA em `TieredDramCntlr`.
- *Hooks*: `HooksManager::registerHook(type, func, arg, order)` recebe ponteiro de função e um `UInt64`.
  Adapte-se a essa API em vez de reescrevê-la.
- Configuração: `Sim()->getCfg()` uma vez, no construtor; `hasKey` para chaves opcionais; validação com
  `LOG_ASSERT_ERROR(cond, "msg com os valores")`. Chave nova em seção própria, com padrão que preserva o
  baseline e documentada no `.cfg`.
- Estatísticas: `registerStatsMetric(obj, core, nome, &var)` (`common/misc/stats.h`); `var` vive até o fim
  e é `UInt64` ou `SubsecondTime`, sem `reinterpret_cast`. Os nomes são interface: scripts dependem deles.
- Concorrência: threads da aplicação e uma ou duas `SimThread` por núcleo. Estado compartilhado entre
  núcleos (época global, LLC, diretório) exige `ScopedLock` (`common/misc/lock.h`) ou dono único.
- Saída de depuração: `LOG_PRINT` ou o padrão `MYLOG` sob `#if 0`; nunca `printf` em código de simulação.
- Headers com nome único em toda a árvore de `common/`: os includes são resolvidos pelo nome.

## Padrões de código
- Invariantes no tipo: `enum class`, `const`, `[[nodiscard]]`, construtores que validam, `std::span`
  e `std::string_view` para visões sem posse. Posse explícita: `std::unique_ptr`/RAII; `new`/`delete` só onde a
  API do upstream exige.
- Interfaces pequenas e uma responsabilidade por classe. Política entra por fábrica ou estratégia, não
  por `if` espalhado. Dependências pelo construtor, sem estado global mutável novo. Abstração ou *template*
  só com um segundo caso de uso real.
- Siga o estilo do arquivo editado (3 espaços na maioria; tabs em `memory_manager.cc`). Arquivos novos:
  `.clang-format` de `.refs/donuts-nvm__donuts` (o `clang-format` não está instalado). Não reformate
  o que não mudou.

## Desempenho (bilhões de eventos por simulação)
- No caminho crítico (acesso à cache, `getReplacementIndex`, modelos de DRAM/NVM, *hooks* por instrução):
  nenhuma alocação, `String`, mapa por chave textual, `dynamic_cast` repetido, `std::function` evitável ou
  varredura da cache inteira. Use contadores incrementais e dados contíguos.
- Locks com o menor escopo, sem E/S dentro deles. Prefira estado por núcleo.
- Otimização exige medida antes e depois (skill `cpp-performance-refactoring`).
