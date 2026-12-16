# Arquitetura independente, estados e correção

## Separação de fontes

**Especificação publicada:** os trabalhos descrevem epochs, commit ligado à política de substituição e PIM para criar logs; LoW complementa LoR e busca evitar logs para dados sem alteração. O CCPE apresenta a proposta geral ([DOI 10.1002/cpe.7574](https://doi.org/10.1002/cpe.7574)); SBAC-PAD 2023 descreve LoW ([PDF](https://cradrs.github.io/sbacpad2023/pdfs/sbacpad/s2p1.pdf)).

**Especificação da tese local:** `4-donuts.tex` labels `sec:DonutsCheckpoints`, `sec:DonutsPersistencia`, `sec:DonutsPIM`, `sec:DonutsEstrategias`, `sec:DonutsHibrida`, `sec:DonutsRecuperacao`, `sec:DonutsIntegracao` e `sec:DonutsGarantias`. Algumas regras têm comentário `AUTHOR_INPUT`, por exemplo ponteiro atômico, metadados CRC/EID, contexto, E/S, ondas LoW, segundo row buffer e regras para blocos remodificados. Isso é uma especificação em evolução, não se deve fechar tais decisões por inferência.

**Comportamento observado em CURRENT:** seleção de epoch, dirty-aware e commit/parcial persist-marker existem. Sem log/recovery, o sistema não demonstra a garantia de recuperação. **Recomendação:** arquitetura em camadas abaixo, condicionada ao fechamento das decisões abertas.

## Modelo de estados conceitual

O diagrama inclui estados de uma epoch e estado global. Estados `LOG_*` e `RECOVERY` são necessários pela proposta, mas não implementados em CURRENT.

```mermaid
stateDiagram-v2
    [*] --> RUNNING
    RUNNING --> COMMIT_BARRIER: threshold / timeout / instruction
    COMMIT_BARRIER --> COLLECTING: serialize and freeze epoch boundary
    COLLECTING --> COMMITTED_PENDING: flush private caches; enqueue dirty LLC blocks
    COMMITTED_PENDING --> LOGGING: LoR/LoW request
    LOGGING --> LOG_PERSISTING: allocate record / PIM copy
    LOG_PERSISTING --> DATA_PERSISTING: log durable before protected data
    DATA_PERSISTING --> COMMITTED_PENDING: another block/epoch write remains
    DATA_PERSISTING --> EPOCH_DURABLE: all epoch cells durable
    EPOCH_DURABLE --> RUNNING: advance persistent epoch pointer; next epoch executes
    RUNNING --> RECOVERY: power failure
    COMMIT_BARRIER --> RECOVERY: power failure
    COLLECTING --> RECOVERY: power failure
    LOGGING --> RECOVERY: power failure
    LOG_PERSISTING --> RECOVERY: power failure
    DATA_PERSISTING --> RECOVERY: power failure
    EPOCH_DURABLE --> RECOVERY: power failure before/after pointer atomic update
    RECOVERY --> RUNNING: undo epochs newer than pointer; restore context
```

Current implementation's observed state machine is narrower: `RUNNING -> COMMITTING/collecting -> next epoch RUNNING`, and a logical persisted notification can arrive; there are no persistent `LOG_*`, `EPOCH_DURABLE`-at-cell, or recovery transitions.

| Estado futuro | Entrada/saída | Falha conforme proposta | CURRENT |
|---|---|---|---|
| RUNNING | acessos, dirty lines, logging strategy ativa; sai em threshold/watchdog | perder caches voláteis; células devem ser estado recuperável atual mais parcial logs/dados | epochs e caches modeladas; sem shadow NVM por valor |
| COMMIT_BARRIER | único boundary global; estabilizar writes/contexto e parar cores | iniciar recovery do pointer e logs existentes | controller trava sets, não pausa globalmente todos os cores nem salva contexto |
| COLLECTING | coletar cópias privadas e LLC dirty; sai ao emitir writes | dados parciais sem undo podem corromper estado | operacional para commit observado |
| COMMITTED_PENDING | epoch encerrou; persistência assíncrona | logs devem proteger cada data write | epoch incrementada; marker é lógico |
| LOGGING / LOG_PERSISTING | produzir registro antigo por PIM e torná-lo durável | registro parcial deve ser detectável e dado antigo permanecer válido | não implementados |
| DATA_PERSISTING | write de dados após log durable | undo incompleto via registros posteriores ao pointer | writes chegam à fila; término de célula não ligado ao EID |
| EPOCH_DURABLE | dados de epoch completos nas células; atualizar pointer atomicamente | pointer antigo se update não completou; senão novo estado completo | não existe distinção entre aceite da write e conclusão das células |
| RECOVERY | selecionar logs pós-pointer, validar e desfazer do EID maior para menor | nova falha recomeça sem alterar logs; idempotência exigida pela tese | ausente |

## Invariantes para implementação e verificação

| ID | Invariante | Como verificar | CURRENT |
|---|---|---|---|
| INV-01 | Bloco dirty da epoch corrente não sofre eviction normal antes do commit | rastrear state transitions e vítimas por set | parcialmente assegurado por `DirtyAwareCacheSet`; casos cobertos por testes existentes, não executados aqui |
| INV-02 | Cada transição dirty contada uma única vez; soma por sets = total LLC | contadores incrementais e varredura assert em harness | implementado e assertado ao final do commit |
| INV-03 | Commit coleta o valor mais novo das privadas antes de write LLC | shadow data e coerência L1/L2/LLC | implementado para cenário testável, não é recovery |
| INV-04 | Registro undo de `(address, epoch)` persistido antes do dado sobrescrito | eventos/ciclo de célula separados | ausente |
| INV-05 | PersistedEID nunca ultrapassa epoch com todos dados/logs duráveis e dependências satisfeitas | assert pointer vs lista de célula concluída | não garantido; evento vem no marcador de rede |
| INV-06 | Todo dado alterado em epoch não persistida é recuperável para predecessor persistido | fault injection após cada evento | ausente |
| INV-07 | Aplicar undo em ordem EID decrescente restaura exatamente estado do pointer | oracle shadow state | ausente |
| INV-08 | Recovery interrompido e repetido é idempotente; registros não liberados cedo | reiniciar após cada write de recovery | ausente |
| INV-09 | Nenhum valor é enviado a I/O externo antes do commit/persist necessário | tracing de I/O/fence e barrier | ausente |
| INV-10 | Todos cores mudam de epoch na mesma fronteira e contexto salvo corresponde à mesma fronteira | interleavings multi-core + oracle | domínio único lógico existe; pausa/contexto ausente |
| INV-11 | Métricas distinguem tráfego do canal, cópia PIM, writes de célula, stall e flush | contadores de recurso | dados/log stats insuficientes |

INV-04 a INV-10 decorrem da recuperação/ordenação explicitadas na tese, sobretudo `subsec:DonutsEstado`, `subsec:DonutsProcedimento`, `subsec:DonutsOrdem`, `subsec:DonutsMulticore` e `sec:DonutsGarantias`. A atomicidade de pointer, checksum e detalhes de registro seguem `AUTHOR_INPUT` e necessitam de resolução antes de aceitar teste/implementação final.

## Análise de falhas do estado atual e esperado

| Ponto de falha | Estado em CURRENT | Resultado atual | Esperado para a implementação completa |
|---|---|---|---|
| antes do commit | dados sujos em caches voláteis, NVM antiga | perda do dirty state; tende a manter bytes antigos, mas não há teste com conteúdo | recuperar exatamente último pointer; nenhuma escrita de dado da epoch corrente |
| durante coleta | parte das writes de commit pode ter chegado à NVM; nenhuma undo | mistura de épocas não recuperável | logs persistidos antes das writes; recovery desfaz toda epoch além do pointer |
| após limpeza da LLC e antes de marker | dirty bits limpos e novas writes possivelmente pendentes | não existe crash/reboot funcional; inconsistent state possível | undo e pointer determinam retomada |
| durante write queue / célula | fila pode ter subset pendente; modelo separa aceite/fim de forma incompleta para epoch | `PERSIST_REQ` pode notificar antes da célula; classificação como persisted indevida | ponteiro só avança depois de dados da epoch completos nas células |
| durante LoR/LoW log creation | nenhum fluxo atual | não se aplica; beta buffer apenas limpa volátil | record parcial detectado, dado antigo ainda intacto |
| após log persistido, antes de data | não implementado | sem prova | recovery pode ignorar ou reaplicar old value com resultado correto |
| após data write parcial, pointer antigo | sem pointer/undo | dado misto permanece | restaurar registros post-pointer, mais recentes primeiro |
| durante recovery | inexistente | não implementado | repetir recovery produz mesmo conteúdo; log não consumido prematuramente |
| concorrência com commit | cache locks e serialized epoch controller existem | núcleo não é pausado; ausência de contexto cria lacuna de fronteira global | pause breve, drenar stores, salvar estado de cada core conforme decisão aprovada |
| write reordering / epoch merge | queue merging por endereço sem EID reportado em inventário | epochs podem compartilhar/combinar pendências | FIFO/dep por EID; não liberar write protected sem log |

Estados, dados persistidos e recuperação nesses casos são inferidos estaticamente a partir do fluxo; nenhum cenário foi executado com fault injection. A investigação não encontrou evidência para classificar qualquer deles como validado.

## Arquitetura recomendada

1. **Epoch API:** manter `EpochManager` genérico e sem conhecimento de cache; interface explícita de boundary/commit request.
2. **Commit engine:** dirty-aware LLC, seleção de linha e coleta; instrumentar cada caminho de writeback (commit e eviction); locks/ordem como CURRENT, mas boundary multicore completo precisa de projeto.
3. **Persistence tracker:** fila de writes com `(address, EID, type)` e evento explícito de chegada/commit de célula; PersistedEID avançado só quando todas as dependências da epoch terminarem.
4. **Log protocol:** interfaces independentes para LoR/LoW; transação do registro retém endereço, antigo valor, EID e detector de escrita interrompida conforme formato decidido. Armazenamento/alocador circular só libera regiões quando ponteiro permite.
5. **PIM timing:** modelar comandos e recursos internos (banco/row buffer/log bank) separados de bytes enviados no canal. A cópia PIM pode reduzir tráfego externo de registro, mas não elimina gravação da célula, latência de flush, consumo/uso de capacidade ou contenção.
6. **Recovery oracle:** estado sombra por bloco; selecionar registro válido com EID > persistent pointer; undo em ordem decrescente; recuperação não apaga metadados até concluir transação segura.
7. **Instrumentation:** estatísticas de hardware simulado separadas de ferramentas/assertions sem custo simulado.

### Melhorias e custo esperado

| Problema observado | Mudança indicada | Benefício | Risco/medida |
|---|---|---|---|
| marcador confundido com célula persistida | persistência por evento de conclusão e EID | recuperável correto | cresce estado/fila; medir latência, ocupação e bloqueio |
| coalescing sem epoch | chave `(address,EID)` e ordem explícita | não funde valores de versões diferentes | mais entradas; testar dois epochs no mesmo address |
| beta flush limpa log | interface `append/persist/reclaim` com estado persistente | logs reais e crash recovery exercitável | metadado/layout ainda indefinido |
| política/sinalização faz scan ou métricas de debug | contadores incrementais, instrumentação fora do caminho frequente | menos trabalho no acesso/commit | preservar assert lento só em harness; comparar walltime separado |
| “PIM sem custo adicional” sem contabilidade | separar canais, células, linha, flush, energia | claim quantitativo verificável | modelo precisa assumir recurso físico e parâmetro |

Correção prevalece sobre latência. Medir desempenho apenas após todos os invariantes aplicáveis passarem em fault injection determinística.

