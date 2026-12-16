# Testes, experimentos e validade das evidências

## Regra da auditoria

Nenhum teste, build ou experimento foi executado nesta auditoria, de acordo com o pedido de análise documental e a prioridade de reutilizar resultados. A existência de um teste é inventário; seus assertions e fixtures mostram o que se pretende verificar, não resultado aprovado. As referências a resultados históricos são evidência histórica ligada ao código 7.4/8.1, não à implementação CURRENT.

## Inventário local do checkout CURRENT

| ID | Arquivo | Objetivo indicado pelo conteúdo | Validade possível | Não cobre |
|---|---|---|---|---|
| T-NVM | `testing/test_nvm.py`, `testing/nvm/nvm_write_queue_test.cc` | modelo de temporização, fila e configurações NVM | reutilizável para o mesmo commit/config após execução documentada | PIM, log, recovery |
| T-EPOCH | `testing/test_epoch.py`, `testing/epoch/epoch_harness.cc`, `versioned_domain_test.cc` | epochs/domínios/hooks/transições e concorrência lógica | diretamente ligada ao 9.0 atual | commit de dados recuperável |
| T-WATCH | `testing/test_watchdog.py`, `testing/scripts/watchdog-log.py` | timeout de tempo/instruções | mesma condição de execução | persistência real / pause global |
| T-COMMIT | `testing/test_commit.py`, `testing/commit/commit_harness.cc` | thresholds, transições MSI-family, coleta de linhas, commits e marker de persistência lógico | mesma implementação/config; harness com shadow states é evidência de mecanismo de commit | célula NVM, undo log, crashes entre writes |
| T-REPL | `testing/test_replacement.py`, `testing/replacement/replacement_harness.cc` | vítimas e comportamento dirty-aware | mesma implementação e parâmetros | recência/consistência fora dos cenários incluídos; logging |
| T-MECH | `testing/test_crash_consistency.py` | parsing e seleção de `none`/`donuts`; chave inválida | configuração | correção de crash consistency |
| T-STATS | `testing/test_stats_init.py` | inicialização/registro de métricas | estatísticas selecionadas | snapshots consistentes em concorrência, data race |
| T-SCRIPT | `testing/test_scripting.py`, `testing/test_configs.py` | infraestrutura geral do simulador | apenas os casos efetivamente executados e registrados | requisito DONUTS isolado |

Não executar novamente suites confiáveis da mesma versão/config sem nova dúvida. Para um novo commit, as suites podem ser reaproveitadas como regressão, mas os resultados antigos não validam alterações no log/recovery.

## Evidência experimental histórica

`PUB-74@e9eebe4` contém os resultados publicados e artefatos locais (`results/*.tar.gz`, planilhas de CPU2017/PARSEC/SPLASH-2). `donuts-old@76f98cb` contém scripts e notas; há também `donuts-nvm__benchmarks@9ce92fa`. A tese Capítulo 5 identifica CCPE 2023 e SBAC-PAD 2023, e ressalva que seus conjuntos usam benchmarks/configurações diferentes. O artigo CCPE reporta redução de 50,6% de writes e overhead abaixo de 2% para seu experimento; o SBAC-PAD discute LoW e multicore. Estes dados são reutilizáveis como registro dos trabalhos publicados, não como validação de CURRENT nem prova dos invariantes.

As tabelas XLSX/CSV e tarballs não foram analisados linha a linha nem associados a hash de binário neste trabalho. O repositório guarda configuração/scripts, mas a relação entre cada resultado e commit exato precisa de metadados do próprio bundle. Classificação: **histórico utilizável parcialmente; reprodutibilidade e proveniência exata não confirmadas nesta auditoria**.

## Testes históricos

- `docs/donuts/evidencias/lrur_logica_extraida.cc` reproduz D1/D2 em uma cópia da lógica LRU-R. O inventário local registra contagem de vítimas sujas, mas isso não substitui a execução da classe original no simulador; marcar como **reprodução de lógica copiada**.
- Testes de aplicações/benchmarks dos forks (FFT, SPEC, PARSEC, SPLASH-2) demonstram execução e performance nas versões históricas; sem injeção de queda e recovery não provam crash consistency. Os caminhos LoR/LoW encontrados em PUB-74/OLD contabilizam operações, mas a inspeção de payloads não encontrou old-value records persistidos: em OLD LoR observa o buffer antes da leitura e o flush limpa somente a estrutura volátil; em PUB-74 `createLogEntry` incrementa só bytes contados.
- Não foi localizado teste histórico end-to-end que injete falha durante logging, persistência e recuperação, nem comparação idempotente de recovery.

## Lacunas e validação futura

| ID | Dúvida | Teste mínimo a desenvolver | Evidência suficiente |
|---|---|---|---|
| VT-01 | Log antigo precede qualquer write protegido? | shadow store, gravação de log com persistência em etapas; cortar entre log/data | em todo corte, recuperar valor do fim do último epoch persistido |
| VT-02 | Ponteiro avança só após células completas? | writes por EID com evento separado de aceite/fim de célula; crash antes/depois do update do pointer | pointer monotônico, nunca aponta epoch parcial |
| VT-03 | Undo de mesmo endereço em epochs sucessivas funciona? | registros com EIDs diferentes e crashes depois de cada write | aplicação newest-to-oldest retorna estado persistido |
| VT-04 | Recovery pode ser reiniciado? | interromper recovery após cada registro e repetir | resultado final idêntico, logs suficientes permanecem até seguro |
| VT-05 | LoR cobre cache hit/primeira modificação? | bloco lido no epoch e bloco limpo herdado de epoch anterior | exatamente um old value necessário por bloco/EID |
| VT-06 | LoW ordena por ondas/banco? | row buffers e eventos de abertura/fechamento por banco | nenhuma célula de dados sobrescrita antes do log persistido |
| VT-07 | Escritas de evicção fora do commit são protegidas? | directory eviction/writeback durante epoch | cada write de dado está precedido de undo persistido |
| VT-08 | Multicore compartilha fronteira/contexto correto? | interleavings determinísticos com dependências e pause | nenhum estado salvo combina observações incompatíveis; contexto validado |
| VT-09 | E/S externa não escapa de epoch incompleta? | fence/I/O boundary e espera até persistência | operação liberada somente quando época necessária recuperável |
| VT-10 | Custos PIM foram deslocados corretamente? | contadores separados canal, comandos PIM, células, row-buffer flush, stalls | balanceamento de tráfego e latência em cada recurso |

Executar esses testes só depois de resolver as decisões do autor apontadas na [arquitetura](CLEAN_REIMPLEMENTATION.md). Não iniciar simulações SPEC completas para estabelecer correção; começar pelos harnesses determinísticos acima. Desempenho só depois das propriedades de recuperação.

