---
name: sniper-codebase-investigation
description: Rastreia o código do Sniper 9.0 deste repositório e compara com as implementações anteriores do autor em .refs/ (donuts_7.4, donuts-old, donuts-hybrid, donuts 8.1, snipersim forks, PiCL, NVOverlay). Use para descobrir como algo funciona de fato, quem chama o quê, onde inserir uma funcionalidade ou em qual repositório um componente já foi implementado e em que estado.
---

# Investigar o código e os forks

## Este repositório
- Base: Sniper 9.0 (CMake e presets; C++20; Python 3). Commit base, estado e conflitos com as
  versões antigas: `docs/donuts/INVENTARIO.md`.
- Rastreie do símbolo para fora: definição → chamadores (`rg -n "\bNome\("`) → configuração que
  o ativa (`rg -n "perf_model/<seção>"`) → estatísticas que registra. Leia só os trechos necessários;
  `cache_cntlr.cc` e `memory_manager.cc` passam de 2.000 linhas.
- Caminho de um acesso à memória: núcleo → `parametric_dram_directory_msi/cache_cntlr.cc` (L1..LLC)
  → `ShmemMsg` → `pr_l1_pr_l2_dram_directory_msi/dram_directory_cntlr.cc` → `dram_cntlr.cc`
  → `DramPerfModel` (`common/performance_model/`). Confira no código antes de citar.
- O histórico explica decisões: `git log -S<símbolo>`, `git log -- <arquivo>`, `CHANGELOG`, `docs/`.

## Forks e implementações do autor (`.refs/`, somente leitura)
- Criar ou atualizar: `.claude/skills/sniper-codebase-investigation/scripts/sync_refs.sh`
  (`--all` inclui `snipersim_bk2`, de 1,1 GB, e `benchmarks-old`, com LFS). Outro local:
  `DONUTS_REFS=<dir>`.
- Os forks **não são intercambiáveis**: o 7.4 e o 8.1 usam `Makefile`/`Makefile.config` e APIs que o
  9.0 mudou. Para isolar o que o autor escreveu, faça o *diff* contra o commit do upstream no próprio
  repositório (ex.: `git -C .refs/donuts-nvm__donuts diff 9ccff91 a749219 -- <arq>`). No 7.4, procure
  as marcas `// Added by Kleber Kruger` e use o histórico.
- Busque em todos os repositórios e em todos os ramos: `rg -n "<termo>" .refs/*/common
  .refs/kleberkruger__donuts_7.4/sniper/common` e `git -C .refs/<repo> log --all -S<termo>`. A ausência
  num repositório não prova que o componente nunca existiu.
- Classifique cada ocorrência em *opera* (é chamada no fluxo), *parcial* ou *esboço*, com
  `repo@commit:arquivo:linha`. Duas versões com comportamento diferente: mostre as duas ao autor.
- Ao confirmar um estado ou encontrar um defeito, atualize o `INVENTARIO.md`.
