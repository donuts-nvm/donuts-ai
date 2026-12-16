# Análise histórica: resultados, falhas e decisões

## Linha do tempo

| Versão | Commit | Achado com evidência |
|---|---|---|
| Protótipos 7.x | `.refs/kleberkruger__snipersim_bk3@fdd1226` | checkpoint por sistema de mensagens; protótipo antigo, APIs de 7.x |
| DONUTS 7.4 | `e9eebe4` | implementação associada à avaliação publicada; LRU-R, LoR/LoW e resultados arquivados |
| donuts-old | `76f98cb` | integrações experimentais de NVM, commit/persistência e logging; notas em `BACKLOG`, `DEVNOTES` |
| donuts-hybrid | `1a5912f` | variante de cache/LRU-R; nome não comprova predictor híbrido |
| reescrita 8.1 | `5c0c7bf`, depois `a749219` | grande commit de port modular sobre `9ccff91`; log/predictor não ligados ao caminho |
| CURRENT | até `c6308965` | porte para Sniper 9.0, epochs, políticas, commit e modelos NVM; sem recovery/log funcional |

O título do artigo CCPE reporta redução de 50,6% de escritas contra o sistema de melhor desempenho comparado e overhead abaixo de 2%; são resultados publicados da configuração/implementação avaliada, não evidência do commit `c6308965` ([Wiley, CCPE 2023](https://doi.org/10.1002/cpe.7574)). O artigo SBAC-PAD apresenta LoW e reporta redução de logging/energia em multicore no cenário estudado ([artigo](https://cradrs.github.io/sbacpad2023/pdfs/sbacpad/s2p1.pdf)). Os números não são comparáveis ao estado atual sem repetir uma avaliação controlada.

## Problemas históricos

Classificação: **B** = bug/defeito confirmado por código; **S** = reproduzido em lógica transcrita, não em simulador; **R** = risco; **H** = hipótese/lacuna.

| ID | Classe | Evidência e causa | Consequência | Tratamento recomendado |
|---|---|---|---|---|
| HIST-01 | S | LRU-R 7.4/8.1 inicializa vítima com via 0 e atualiza apenas quando `lru_bits > max_bits`; quando apenas o MRU está limpo, bits empatam em zero e via suja pode ser escolhida. Cópia para reprodução está em `docs/donuts/evidencias/lrur_logica_extraida.cc`; documento local registra 10.598 vítimas sujas por 10^6 operações aleatórias. | Evicção no meio da época; viola retenção pretendida. Reprodução usa cópia, não o Sniper original. | Não portar algoritmo; testar conjunto com único candidato limpo e comparar com estado real.
| HIST-02 | B | LRU-R tinha caminho de threshold que retornava via sem atualizar posição LRU (inventário `INVENTARIO.md:193-194`). | recém inserido pode ser primeira vítima no próximo miss; regressão da política. | Atualizar recência após toda inserção/retorno e testar caso mínimo.
| HIST-03 | B | Outras políticas da beta 8.1 selecionam vítima antes do threshold; com todos dirty, MRU/NMRU/NRU/PLRU/SRRIP falham, Random/Round-Robin podem recursar. Fábrica aceitava somente LRU, então não há evidência de impacto nos resultados beta. | variáveis não operacionais apesar de classes existentes. | Factories precisam expor só opções cobertas e validar todos dirty/upgrade/free-way.
| HIST-04 | B/R | `WriteBufferPerfModel` histórico: total de latência não atualizado, acumulador sem inicialização, flush conta repetidamente entrada, coalescing só por endereço (inventário D3). | estatísticas incorretas, comportamento indefinido e possibilidade de fundir writes de epochs distintas. | Reescrever FIFO com chave `(address, epoch)` e testes de FIFO/flush/coalescing.
| HIST-05 | B | `EpochManager` beta não incrementava `core_id` ao construir mapeamento (D4); com vários domínios mapeia núcleo ao controlador incorreto. DONUTS 1-domínio não aciona o caso. | epochs por domínio erradas em projetos multi-domain. | Validar partições com 1, 2, 3+ domínios e mapeamento de fronteiras.
| HIST-06 | B | `EpochPredictor` beta tem inserções/printf de teste no construtor, configuração default inválida e alinhamento size/associativity potencialmente inválido (D5); fluxo não consulta predictor. | nenhum predictor adaptativo funcional; configuração pode abortar, saída e custo de host. | Só reconstruir após definir medição/regra e testar consulta/update/eviction.
| HIST-07 | B | beta registra enum de 4 bytes como ponteiro `UInt64` (BETA-81 `nvm_cntlr.cc:56-57`). | leitura fora do objeto/UB na métrica. | Métrica tipada separada em inteiro de largura adequada.
| HIST-08 | B | beta `LogRowBuffer::flush()` apenas limpa armazenamento volátil e tem TODO para gravar; controller NVM delega acessos sem LoR/LoW (`nvm_cntlr.cc:38-78`). | sem log persistente, sem crash recovery; nomes de classe/config são esqueleto. | Descartar como implementação; preservar apenas o requisito de buffer como ideia.
| HIST-09 | B | `HOOK_EPOCH_PERSISTED` era declarado mas não emitido no beta, conforme busca de chamadores e `INVENTARIO.md:49`. | consumidores nunca observam persistência lógica. Em CURRENT existe emissão, mas depende do marcador de rede. | Testar hook por ordem e distinguir evento lógico de persistência de célula.
| HIST-10 | B/R | cache beta faz varredura da LLC em cada inserção para capacidade suja (D10), e tem printf por bloco/commit (D8). | custo de host alto no caminho quente; métricas de parede contaminadas. | contador incremental e logging de depuração desativado no caminho normal.
| HIST-11 | H | Nenhuma versão examinada demonstra ponteiro persistente, recuperação undo e retomada de contexto em fluxo completo; a tese marca parte desses detalhes como `AUTHOR_INPUT`. | não se pode concluir crash consistency dos códigos históricos. | exigir shadow state e crashes injetados em todas as fases antes de declarar correto.
| HIST-12 | B/R | CURRENT `PERSIST_REQ` dá época como persistida quando o marcador chega ao controller, apesar de a fila/célula não confirmar conclusão; escritas da fila podem misturar epochs (`commit_cntlr.cc:242-257`, `dram_cntlr_interface.cc:53-55`, `INVENTARIO.md:175-176`). | PersistedEID pode avançar prematuramente; invalida base de recovery e semântica de “última época persistida”. | Tracker de persistência por EID deve observar conclusão na célula e dependências FIFO.
| HIST-13 | R | CURRENT commit emite escritas de dados sem log, enquanto inserções podem expulsar entrada do diretório e iniciar writeback no fluxo normal (inventário `INVENTARIO.md:171-174`). | persistência parcial sob queda. | Antes de logging, mapear todo caminho de escrita (eviction, writeback, commit, metadata) e garantir log-before-data.
| HIST-14 | B | Em `donuts-old@76f98cb`, `NvmCntlrDonuts::getDataFromNvm` chama `logDataToNvm` antes de `NvmCntlr::getDataFromNvm` preencher `data_buf` (`nvm_cntlr_donuts.cc:78-92`). `createLogEntry` só guarda o ponteiro no map, sem `memcpy` (`:132-137`); `LogRowBuffer::flush` só limpa o map (`:36-46`). LoW também passa o `data_buf` novo antes de executar `putDataToNvm` (`:96-110`). Em PUB-74 `createLogEntry` só incrementa contabilidade de bytes (`nvm_cntlr.cc:218-223`). | chamadas de logging e contadores existem, mas não guardam valor antigo persistente; LoR ainda lê buffer antes do dado. Os forks não implementam undo-log funcional como bytes persistidos. | Não reutilizar os resultados de contagem de log como evidência de recuperação; reconstruir old-value path e persistência real em shadow store.
| HIST-15 | B/R | Em OLD, `checkpoint()` registra o EID persistido imediatamente após `epoch_manager->commit()` (`nvm_cntlr_donuts.cc:165-182`); em PUB-74, commit chama `registerPersistedEID` logo após `checkpoint()` (`cache_cntlr.cc:1928`), sem confirmação independente de todas as gravações nas células. | PersistedEID mede fronteira lógica do código histórico, não necessariamente durabilidade em célula. | Separar conclusão de writes e avanço do pointer persistente.

Os detalhes D1–D16 estão no inventário local `docs/donuts/INVENTARIO.md:187-213`; os itens acima destacam os que afetam arquitetura e correção. D11–D15 referem-se a getters de estatísticas e não demonstram defeito no mecanismo de cache; devem ser corrigidos/evitados caso essas métricas entrem nos testes.

## Avaliação das soluções

- **Reaproveitável conceitualmente:** epochs e hooks separados; commit por evento da LLC; filtro dirty-aware sobre política original; contadores por conjunto e por LLC. LoR/LoW podem ser preservadas apenas como gatilhos conceituais do artigo, não suas implementações históricas de payload. CURRENT tem testes/harnesses para os módulos existentes, ainda não executados nesta auditoria.
- **Reescrever antes de portar:** LRU-R histórica com D1/D2; write buffer genérico por endereço sem EID; NVM controller beta; predictor beta; logging buffer sem persistência.
- **Incorreto como implementação de undo:** o código de PUB-74/OLD auditado não copia nem persiste payload de old value nos pontos encontrados; o caso OLD chama logging antes de preencher o buffer de read. Isto é mais forte que falta de teste: os caminhos lidos não produzem um undo record de conteúdo.
- **Não comprovado:** LoR/LoW de PUB-74/OLD satisfazerem todas as garantias de falha, por falta de log/store/pointer/recovery executável e prova de ordem persistente.
- **Abordagem atual a preservar como fase intermediária:** commit assíncrono modelado para temporização, com escopo estreito de configuração. Deve ser rotulado como “commit modelado”, nunca como crash consistency completa.

## Questões históricas e literatura

O Sniper PR #25 trata do suporte NVM no upstream e foi aberto em 27/11/2024; não é um PR de DONUTS nem valida crash consistency ([PR #25](https://github.com/snipersim/snipersim/pull/25)). Os clones locais contêm a tese e resultados 7.4, mas os PDFs integrais de WSCAD e CCPE não estão ambos no clone da tese; a página Wiley e PDF SBAC-PAD foram consultados na web. Não encontrei via consulta pública nesta passada Issues/PRs específicos adicionais com decisões de implementação do DONUTS.

