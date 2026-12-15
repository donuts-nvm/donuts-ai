---
name: simulation-validation
description: Prova que uma implementação no simulador está correta e que o baseline não mudou — reprodução do defeito, testes de unidade e de integração, replay determinístico de trace, comparação de estatísticas (compare_stats.py), invariantes de crash consistency, suítes de regressão do Sniper e experimentos reprodutíveis. Use ao terminar uma mudança, ao avaliar uma implementação existente ou quando perguntarem se algo funciona.
---

# Validar

Mostre sempre o comando executado e a saída relevante. Teste o comportamento observável, não a
implementação: o valor esperado vem da especificação ou de uma conta explicada **antes** de rodar.

## 1. Compilar sem avisos novos
`cmake --build --preset x86-sde-debug 2>&1 | grep -E 'warning|error'` (também no Release). Aviso
novo em código do projeto é defeito.

## 2. Baseline intocado (regressão exata)
O replay de um trace SIFT é determinístico (verificado: 365 métricas, 0 diferenças entre execuções).
```sh
V=.claude/skills/simulation-validation/scripts
$V/replay.sh /tmp/ref/base -c gainestown     # no commit anterior (git worktree) ou antes da mudança
$V/replay.sh /tmp/new/base -c gainestown     # depois, com o recurso desligado
$V/compare_stats.py /tmp/ref/base /tmp/new/base   # sai com 0; "só em B" = contadores novos, esperado
```
O trace padrão é o FFT com 1 núcleo, em `.refs/traces/`; outro trace: `TRACE=<arq.sift> NCORES=<n>`.
Mudanças em coerência, na LLC compartilhada ou em sincronização: repita com 4 núcleos. `time.walltime`
(tempo do host) é ignorado.

## 3. Unidade e integração
- **Reproduza antes de corrigir:** o teste falha sem a correção e passa com ela. Mostre as duas saídas.
- Unidade: política, preditor, *buffers*, contabilização, validação de parâmetros. Teste a classe real,
  compilada contra os headers do simulador; uma cópia da lógica (como em `docs/donuts/evidencias/`)
  deve ser declarada como cópia.
- Integração: um microprograma em `test/` com padrão de acesso conhecido, e a verificação dos contadores
  esperados. Inclua limites: fila vazia ou cheia, conjunto no limiar, configuração inválida, recurso
  desligado e *multi-core*.

## 4. Invariantes de crash consistency
Verifique por contadores ou asserções num modo de teste. Para ordem de persistência e recuperação, use
um estado-sombra por bloco (valor e época na NVM e no *log*), já que o Sniper não guarda dados fora
da injeção de falhas. Para o DONUTS (cite a seção da tese de cada um):
- nenhum bloco sujo sai da LLC no meio da época (ver D1);
- após o *commit*, nenhum bloco sujo da época encerrada fica na LLC, e o EID avança 1;
- cada bloco modificado é escrito na NVM uma vez por época após o *commit*;
- registros: LoR = leituras da NVM + primeiras modificações de blocos de épocas anteriores; LoW = blocos escritos;
- o *log* é gravado antes do dado que ele protege (`subsec:DonutsOrdem`);
- nenhuma época dura mais que o *timeout* do *watchdog* mais um intervalo de verificação.
Regra marcada `AUTHOR_INPUT`: teste-a e informe que ainda não foi validada pelo autor.

## 5. Suítes do Sniper
`make regress_scripting` (~2,5 min) a cada mudança em *hooks* ou scripts;
`testing/test_configs.py --only <cfg> --cores 1,2` ao mudar configurações; `make regress` antes de uma
entrega grande. Elas rodam em diretórios temporários.

## 6. Experimentos
- Fixe binário, configuração, carga, aquecimento, núcleos e máquina; registre commit, compilador,
  flags, comando e diretório de saída (novo, nomeado por experimento, commit e configuração; nunca
  sobrescreva resultados).
- Tempo simulado é determinístico no replay; o tempo de parede do simulador varia: repita (≥ 3) e
  relate a dispersão. Em execução direta (não replay), repita também as métricas simuladas.
- Sanidade antes de aceitar: latências na faixa configurada, nenhum contador negativo ou perto de 2⁶³
  (estouro), número de *commits* coerente com o tamanho da LLC e com as escritas. Número estranho é
  defeito a investigar.

## Relatório
Níveis atingidos (1–6), comandos e saídas resumidas, o que não foi testado e por quê.
