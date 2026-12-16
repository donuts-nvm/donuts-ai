# Histórico técnico e reconstrução

## Bases e versões

| Identificador | Repositório/commit | Base | Papel na auditoria |
|---|---|---|---|
| BASE-90 | `snipersim__snipersim@7500506e593f316f751d52008679a0eefec534d7` | Sniper 9.0 | upstream limpo usado neste checkout |
| BETA-81 | `donuts-nvm__donuts@a7492190def3fbcf34d0db5afdfc7805f9533fee` | Sniper 8.1, parent `9ccff91` | reescrita modular beta |
| OLD | `donuts-nvm__donuts-old@76f98cb658d9f0145c1ab087944bc484e8ea103f` | pré-8.1 | experimentos com NVM, mensagens, LoR/LoW |
| HYB | `donuts-nvm__donuts-hybrid@1a5912fe9cec5393aee4c64a9fe40553d4595023` | pré-8.1 | variante de política/cache; sem híbrido LoR/LoW operacional comprovado |
| PUB-74 | `kleberkruger__donuts_7.4@e9eebe40c697b094963a98a38d890cbcb6b1b953` | Sniper 7.4 | versão associada aos resultados publicados da tese |
| CURRENT | `donuts-ai@c6308965` | Sniper 9.0 | código atual deste checkout |

Sniper 9.0 original é CMake/C++23 neste checkout (`CMakeLists.txt`, commit BASE-90). O 7.4/8.1 usa APIs e build anteriores; a beta 8.1 não é um patch aplicável diretamente. Os diretórios de `common/` são include paths, por isso headers duplicados de versões antigas causam colisões. Confira `docs/donuts/INVENTARIO.md:7-15,215-238`.

## Modificações funcionais em CURRENT

| Grupo de modificação em relação a BASE-90 | Arquivos/pontos principais | Função e estado observado |
|---|---|---|
| Seleção e hooks | `mechanism_type.*`, `simulator.*`, `hooks_manager.*`, `py_hooks.cc` | chave `none/donuts`, hooks de epoch e roteamento para módulos |
| Épocas e watchdog | `epoch_*`, `versioned_domain.*`, `watchdog.*`, `core_manager.*` | EID/domínios/dependências e timeout; sem persistência física/recovery |
| Políticas e cache | `dirty_aware_*`, `cache_cntlr.cc`, `cache_block_info.*` | state dirty-aware e integração na LLC; pontos de extensão sobre cache 9.0 |
| Mensagens e diretório | `shmem_msg.*`, `dram_directory_cntlr.*`, `dram_cntlr_interface.cc` | `COMMIT_REQ`, `PERSIST_REQ`, transição de coerência e marker lógico |
| Temporização NVM | `performance_model/nvm/*`, `nvm_write_queue.*`, `dram_perf_model.*`, `config/memory_organizations/*` | latência separada e modelos/fila; sem comandos DDR/PIM, row-buffer state ou log |
| Memória híbrida | `hybrid/*`, `memory_manager.cc`, configs de organização | organização de páginas DRAM/NVM auxiliar ao cenário de memória; DONUTS atual explicitamente recusa híbrido |
| Estatísticas e ferramentas | `system_stats.*`, `testing/*`, harnesses e scripts de trace | observação/verificação de lógica; snapshots não salvam estado persistente |
| Documentação/config | `docs/donuts/*`, `config/base.cfg` | guia e parâmetros; não provam funcionamento do mecanismo |

Os números de arquivos na alteração acumulada não equivalem ao número de alterações DONUTS: o delta desde BASE-90 inclui mudanças de NVM, híbrido, ferramentas e manutenção do simulador. A mudança do DONUTS deve ser lida por commits e call path, não por contagem bruta de arquivos.

### IH-01 — Seleção do mecanismo e épocas

Arquivos: `common/crash_consistency/mechanism_type.{h,cc}`, `epoch_manager.*`, `epoch_cntlr.*`, `versioned_domain.*`, `watchdog.*`, hooks e inicialização do simulador. BASE-90 não continha este mecanismo. CURRENT usa a chave `crash_consistency/mechanism` (`none` por padrão, `donuts` explicitamente), mantém SystemEID/PersistedEID lógico e publica hooks para início/fim/timeout/persistência. `EpochCntlr::advance` chama hooks em sequência e incrementa a época; `notifyPersisted` protege a ordem lógica. Veja `mechanism_type.cc:12-42`, `epoch_cntlr.cc:40-108`.

Estado: implementado e possui suites unitárias/de integração no repositório, mas esta auditoria não as executou. É infraestrutura lógica de épocas; PersistedEID não é metadado persistente na NVM nem prova que células concluíram a gravação.

### IH-02 — Conjuntos de cache dirty-aware

Arquivos: `common/crash_consistency/donuts/cache/replacement_policy/dirty_aware_*`. A implementação aplica regra comum em `dirty_aware_cache_set.cc:19-64`: busca via livre; caso contrário recusa vítimas sujas ou em `SHARED_UPGRADING`; solicita commit quando o limiar exige ou não há candidato. Subclasses preservam critérios de substituição do Sniper. Factory escolhe variantes e carrega limiares.

Estado: integrado ao caminho de substituição da LLC e coberto por harnesses/scripts existentes (`testing/replacement/replacement_harness.cc`, `testing/test_replacement.py`). Isso demonstra coerência da política, não logging ou recovery.

### IH-03 — Commit da LLC e coerência

Arquivos: `commit_cntlr.{h,cc}`, `parametric_dram_directory_msi/cache_cntlr.cc`, diretório MSI, `shmem_msg.*`, `dram_cntlr_interface.cc`. `prepareInsertion` é chamado antes de EX/SH reply inserir uma linha (`cache_cntlr.cc:2617-2619`); gatilhos incluem limiar do conjunto, total da LLC e watchdog. O controller trava sets em ordem, chama `EpochCntlr::commit`, coleta valor mais recente das caches anteriores, limpa cada linha e envia `COMMIT_REQ` (`commit_cntlr.cc:155-239`). Diretório encaminha escritas e `PERSIST_REQ` ao controller de memória (`dram_directory_cntlr.cc:1231-1275`); este chama `notifyPersisted` ao receber o marcador (`dram_cntlr_interface.cc:53-55`, `commit_cntlr.cc:270-276`).

Estado: caminho operacional de commit no simulador, com testes declarados em `testing/test_commit.py`/`testing/commit/commit_harness.cc`. Não é checkpoint recuperável. O commit escreve a NVM parcialmente sem log; uma falha pode deixar estado misto. O marcador de persistência passa pela rede após os pedidos, mas não aguarda a conclusão de gravação da célula em fila/modelo NVM. Também não há pausa completa dos cores nem contexto salvo. As limitações estão explicitadas em `mechanism_type.cc:37-40` e `docs/donuts/INVENTARIO.md:169-185`.

### IH-04 — NVM e filas

Arquivos: `common/performance_model/nvm/`, `nvm_write_queue.*`, `config/memory_organizations/nvm.cfg`. Foram adicionados modelos de latência para NVM, opções de fila e configurações de organizações de memória. Os modelos quantificam latência/filas; não modelam linha DDR, banco de log, PIM, registro nem estado recuperável. A fila não mantém ordenação/coalescing por EID segundo a auditoria estática registrada em `docs/donuts/INVENTARIO.md:93-101,169-184`.

### IH-05 — Logging e predictor na beta 8.1

Em BETA-81, `donuts/nvm/nvm_cntlr.cc` constrói `LogRowBuffer` e `EpochPredictor`, mas `getDataFromNvm`, `putDataToNvm` e `logDataToNvm` apenas delegam ao controller base (linhas 62-78 do arquivo no commit BETA-81). `LogRowBuffer::flush` incrementa contador e limpa o mapa, com comentário `TODO: Write data in the log memory region?` (linhas 38-47). O predictor recebe entradas de demonstração no construtor e não é chamado pelo fluxo do controller. O registro estatístico faz `reinterpret_cast<UInt64*>` de um enum menor (linhas 50-58), leitura estática com risco de UB/alinhamento/overread. Portanto: estruturas presentes, LoR/LoW não integradas, PIM e persistência do log não implementados operacionalmente.

Nos commits PUB-74 e OLD há overrides de acesso NVM com chamadas de logging e contadores, além de protótipos de row buffer/comandos. Inspeção dos payloads muda a classificação: em OLD o logging-on-read é chamado antes do buffer ser preenchido pela leitura, `createLogEntry` não copia o payload, e `flush` descarta o mapa; o write path chama logging com o novo valor antes da escrita. Em PUB-74 `createLogEntry` só aumenta o número de bytes contabilizados. Assim há instrumentação/temporização do caminho de “log”, mas não evidência de registros undo com valor antigo persistido. Não há região persistente, recovery nem ordem de célula end-to-end. Em OLD, versões anteriores do controller foram conservadas como arquivos comentados; trate-as como histórico, não código ativo.

## Fluxos independentes para reconstrução em base limpa

1. **Épocas:** acrescentar tipos genéricos sem dependência de DONUTS; ligar domínio, controlador e watchdog. Preservar baseline com factory/config default. Ver `epoch_cntlr.cc`, `epoch_manager.cc`, `watchdog.cc` em CURRENT.
2. **Políticas:** implementar wrapper dirty-aware sobre interfaces de replacement originais; manter critérios da política e separar seleção de vítima da decisão de commit. Contadores incrementais são necessários para remover varredura da LLC no caminho frequente.
3. **Commit:** integrar no ponto de resposta EX/SH antes da inserção, serializar commits com lock ordering fixo, coletar linhas privadas e atualizar coerência/estado da LLC/diretório de forma coordenada. Fazer o commit deixar apenas registros limpos na LLC. Não alegar crash safety nesta fase.
4. **Persistência:** cada write do commit deve portar EID e seguir uma fila que preserve ordem de época. `PersistedEID` só pode avançar ao confirmar completude nas células, não na chegada da mensagem ao controlador.
5. **Logging PIM:** definir layout e interface de log com valores antigos, endereço, época e validação; separar comando interno PIM, tráfego no canal, buffer/linha e gravação nas células. Só depois integrar LoR ou LoW com primeira modificação e ordering.
6. **Recovery:** implementar ponteiro persistente, seleção dos registros posteriores ao ponteiro e undo do mais novo para o mais antigo. Reinício do recovery deve ser idempotente. Preservação do contexto e E/S dependem de decisão explícita da especificação.

Os itens 4–6 são requisitos de projeto ainda não presentes como fluxo funcional em CURRENT; layout de log, torn/checksum, alocação circular, flushes e algumas regras de estratégia têm comentários `AUTHOR_INPUT` na tese. Ver [CLEAN_REIMPLEMENTATION.md](CLEAN_REIMPLEMENTATION.md) antes de codificá-los.

## Fontes

- Sniper original: `.refs/snipersim__snipersim@7500506e`.
- Delta beta 8.1: `.refs/donuts-nvm__donuts` parent `9ccff91`, reescrita principal `5c0c7bf`, HEAD `a749219`.
- Evolução OLD: `git log` em `.refs/donuts-nvm__donuts-old`, commits `57e2c20` (log inicial), `0aedab8` (PIM), `f23b1d5` (async commit), HEAD `76f98cb`.
- Evolução 7.4: `git log` em `.refs/kleberkruger__donuts_7.4`, commits `eedba78` (modelos LoR/LoW), `b65f285` (resultados LoR/LoW), HEAD `e9eebe4`.
- Sniper 8.1 NVM patch: `.refs/kleberkruger__snipersim@8448c32`; o upstream PR #25 está listado como aberto na consulta pública.

