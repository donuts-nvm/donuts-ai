# Plano incremental para a nova implementação

Este plano decorre do diagnóstico nos documentos irmãos. Itens que dependem de semântica marcada `AUTHOR_INPUT` devem ser fechados na tese/projeto antes da implementação correspondente. Cada atividade deve gerar commit separado pelo responsável futuro; esta auditoria não alterou commits.

| ID | Objetivo e estratégia | Dependências/riscos | Testes existentes ou novos | Critério objetivo de conclusão |
|---|---|---|---|---|
| A-01 | Congelar BASE-90/current baseline: hash, config, trace e stats em diretório de saída novo | requer ambiente/build conhecido; replay não foi feito nesta tarefa | `simulation-validation` replay e compare stats | recurso desligado, stats idênticas ao baseline para casos acordados |
| A-02 | Fechar decisões abertas: pointer, layout/checksum, regras LoR remodification, ondas LoW, log regions/reclaim, predictor, pausa/contexto e I/O | tese tem `AUTHOR_INPUT`; risco de inventar garantias | leitura de artigos + respostas documentadas do autor | cada questão recebe decisão/fonte ou fica explicitamente fora de escopo |
| A-03 | Especificar e testar contrato dirty-aware / replacement e contadores | depende de A-01 | reaproveitar T-REPL; regressões de candidato único limpo, dirty threshold, SHARED_UPGRADING | nenhuma victim dirty fora de commit; contadores batem com varredura oracle |
| A-04 | Formalizar commit boundary e serialização da LLC/diretório | A-03 | T-COMMIT + testes multicore determinísticos | cada epoch encerra uma vez, EID avança 1, valores privados mais novos chegam à LLC antes do write |
| A-05 | Definir fronteira multicore, drenar writes e estado/contexto | A-02,A-04 | teste concorrente com dois cores; novos eventos de barrier/context | todos cores em mesma epoch; contexto pertence à fronteira testada |
| A-06 | Separar chegada de write, aceite na fila e conclusão em célula por EID | A-02,A-04 | T-NVM e novo teste de fila por EID | eventos ordenados; PersistedEID não muda antes de todas writes da epoch concluírem |
| A-07 | Implementar persistence tracker e pointer persistente atômico conforme decisão | A-02,A-06 | teste de cortes antes/depois de cada write/pointer | pointer sempre indica epoch completa; crash antes update preserva pointer anterior |
| A-08 | Implementar log records/alocador/validação sem LoR/LoW ainda | A-02,A-07 | unit tests de alocação, reuso, registro parcial/torn | address/EID/old-value recuperáveis; reuso só após safe point definido |
| A-09 | Implementar LoR e detecção de primeira modificação de bloco herdado | A-08 | novos casos para miss, hit dirty, cache-resident prior epoch e repeated write | registros corretos e únicos segundo regra aprovada; dado protegido |
| A-10 | Implementar LoW e ordenação por ondas/banco | A-08,A-06 | fault injection entre log flush e data write | para todo data-cell write, undo-cell durable precede; perdas de log parcial detectadas |
| A-11 | Implementar predictor só após política/medição fechadas | A-02,A-09,A-10 | teste de região hit/miss, atualização, eviction e PC source | estratégia escolhida igual à regra aprovada em casos determinísticos; sem side effects de construtor |
| A-12 | Implementar recovery de log post-pointer | A-07,A-08,A-09/A-10 | fault-injection harness com shadow NVM | após falha em todo ponto, NVM igual ao estado do pointer; newest-first correto |
| A-13 | Tornar recovery reiniciável e testar metadados/log cleanup | A-12 | interruption after each undo; rerun | recovery repetido produz mesmo estado; nenhuma entrada necessária é reciclada |
| A-14 | Completar concorrência, pause e contexto | A-05,A-12 | interleaving trace multicore, fault at commit boundary | contexto e memória representam fronteira comum; sem deadlock/race no modelo |
| A-15 | Integrar I/O/fence se requisito confirmado | A-02,A-07 | teste de saída externa suspensa até persistência necessária | I/O nunca liberada antes de pointer esperado |
| A-16 | Modelar PIM e contabilizar desempenho | A-06,A-08,A-09,A-10,A-12 | microbench de comandos/filas; T-NVM reaproveitado parcialmente | canal, PIM, cells, flush/stalls contados separadamente; benchmark reproduzível |
| A-17 | Comparar com literatura e resultados históricos após correctness | A-12..A-16 | configs equivalentes a PUB-74 e artigos; sem repetir onde artefatos confiáveis servem | diferenças explicadas por version/model/config; sem ajuste arbitrário para igualar paper |

## Ordem e riscos

Dependências: A-01 precede mudanças; A-02 precede escolhas de semântica; A-03/A-04 estabilizam cache e fronteira; A-06/A-07 tornam durabilidade observável; A-08–A-10 implementam logging; A-12–A-14 demonstram recuperação; A-16/A-17 medem custo e reproduzem resultados. Não executar workload longo antes dos testes de shadow-state, order e recovery.

Riscos de projeto centrais: (1) interpretar `PERSIST_REQ` como conclusão de célula; (2) coalescer endereços de EIDs diferentes; (3) esquecer writes fora de commit, especialmente eviction/invalidação; (4) reciclar regiões de log necessárias; (5) transferir métrica de canal como custo de célula eliminado pelo PIM; (6) usar eventos de tempo para inferir ordem quando o subsistema Sniper permite tempo não monotônico.

## Checklist por entrega futura

1. Dizer requisito e invariantes afetados.
2. Adicionar teste que falha sem a implementação e provar ordem/correção com shadow state.
3. Mostrar baseline desligado intacto por replay determinístico.
4. Relatar validação exata e comandos, sem declarar crash consistency a partir de compilação/execução.
5. Atualizar a matriz e os estados de evidência, incluindo resultados negativos.
6. Só então medir desempenho simulado e custo do host separadamente.

