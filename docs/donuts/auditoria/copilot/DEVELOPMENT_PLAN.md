# Plano incremental de desenvolvimento

## A-01: Congelar baseline

Registrar binário, config e replay baseline. Reuso: test_epoch, test_replacement, test_commit, test_nvm. Critério: replay determinístico e baseline com mecanismo disabled inalterado.

## A-02: Separar persistência

Criar interface que distingue canal, chegada à fila, gravação da célula e epoch persisted. Critério: testes contam cada evento separado.

## A-03: Estado-sombra e injeção

Representar value, epoch, log and checkpoint no modo de teste. Critério: falha em estados parciais produz estado observável determinístico.

## A-04: Estrutura de log

Implementar registro, regiões, allocator e metadados. Metadados mínimos devem ser decididos pelo autor. Critério: alocação/liberação por epoch sem reutilização prematura.

## A-05: LoR

Registrar leitura e primeira modificação. Critério: todo dirty block tem undo record; primeira modificação gera somente um registro.

## A-06: LoW

Registrar antes da substituição do valor. Critério: para cada data write, undo record precede data nas células.

## A-07: Coalescing por epoch

Substituir chave por endereço por `(address, epoch)`. Critério: duas epochs no mesmo endereço resultam em duas entradas na ordem correta.

## A-08: Predictor

Medir modified/read ratio e prever por região/PC. Critério: medição, consulta e update com contadores positivos; LoW default explícito.

## A-09: Persisted pointer

Atualizar somente após completar a epoch. Critério: pointer não avança antes de todas as células.

## A-10: Recovery

Selecionar registros posteriores ao pointer e aplicar newest→oldest. Critério: repeated recovery produce the same state.

## A-11: Contexto

Salvar/restaurar PC e registradores por core. Critério: contexto pertence ao commit e não é evicted.

## A-12: Multi-core

Pausa global, coleta privada e epoch única. Critério: todos os cores encerram escritas pendentes antes da próxima epoch.

## A-13: I/O

Antecipar commit e esperar persistência antes de liberar operação. Critério: sem dado externo desfeito.

## A-14: Performance

Medir só após correctness: CPI, canal, largura interna, log writes, pausa, tempo simulado e walltime separados.

## Riscos

- portar patch antigo cria incompatibilidade;
- otimizar antes da prova de log compromete recovery;
- pointer não distingue receive de cell persist;
- constantes de 40 ns/region size sem autorização;
- preditor pode introduzir overhead não especificado.
