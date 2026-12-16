# Auditoria DONUTS no Sniper 9.0

## Escopo e método

Esta documentação registra a inspeção local feita em 15/12/2026. O checkout investigado está em `c6308965`; o ponto de referência Sniper 9.0, anterior às mudanças DONUTS neste repositório, é `7500506e` (`snipersim/snipersim`). A comparação histórica usa clones locais em `.refs`, cujos commits estão identificados em [IMPLEMENTATION_HISTORY.md](IMPLEMENTATION_HISTORY.md). A especificação local é a tese `kleberkruger__tese-doutorado@686efee`, sobretudo Capítulos 4 e 5 e `src/prompts/implementacao.md`.

Foram lidos `CLAUDE.md`, os documentos de `docs/donuts/` fora de `copilot`, as instruções e skills em `.claude/`, e a tese. Os clones de `.refs/` foram inventariados; a comparação de código concentrou-se nos forks DONUTS, Sniper original e commit atual. PiCL/NVOverlay e o histórico integral de todos os branches/PRs do GitHub não receberam revisão de código completa nesta passada. A auditoria é read-only quanto a código, configurações, testes, branches e commits. Não foram executados testes, builds nem simulações; os resultados de suites citados são inventários de testes existentes ou declarações documentadas, não uma validação feita nesta auditoria.

## Resultado resumido

O checkout atual é uma implementação em progresso sobre Sniper 9.0. O caminho de épocas e commit da LLC é operacional no simulador: alterações são coletadas das caches privadas, blocos MODIFIED da LLC são enviados ao diretório por `COMMIT_REQ`, e um `PERSIST_REQ` subsequente atualiza o estado lógico de época persistida. Isto não implementa crash recovery: a mensagem de persistência não comprova gravação física das células e o caminho não tem undo log, ponteiro persistente nem injeção/recuperação de falhas end-to-end.

As políticas dirty-aware preservam blocos modificados da substituição ordinária e solicitam commit antes de uma inserção que não tem vítima elegível. O mecanismo exige NVM como memória principal, LLC única write-back e um domínio de época. O modelo de NVM/filas ainda não fornece os comandos/linhas/bancos necessários para validar PIM, ordem do log e persistência de célula.

A literatura e a tese especificam ideias diferentes em graus diferentes de autoridade. A tese em `.refs` contém comentários `AUTHOR_INPUT`: alguns detalhes nela são extensões propostas ou decisões ainda pendentes, não requisitos publicados. O artigo CCPE descreve epochs dinâmicas, logging por PIM e checkpoint associado à política de substituição; o artigo SBAC-PAD 2023 apresenta LoW como extensão à LoR. Esses artigos não validam o código atual. O PDF do WSCAD 2021 não foi encontrado localmente; seus detalhes são tratados via tese/referência, com essa limitação explícita.

## Documentos

- [IMPLEMENTATION_HISTORY.md](IMPLEMENTATION_HISTORY.md) — base original, commits e reconstrução funcional.
- [HISTORICAL_ANALYSIS.md](HISTORICAL_ANALYSIS.md) — versões, defeitos, evidências e lições.
- [TESTING_AND_LESSONS.md](TESTING_AND_LESSONS.md) — inventário de verificações e validade de resultados.
- [CLEAN_REIMPLEMENTATION.md](CLEAN_REIMPLEMENTATION.md) — estados, invariantes, falhas e arquitetura recomendada.
- [REQUIREMENTS_TRACEABILITY.md](REQUIREMENTS_TRACEABILITY.md) — requisitos, código, evidências e lacunas.
- [DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md) — sequência de trabalho e critérios objetivos.

## Limites da auditoria

As conclusões sobre código são inspeção estática do commit identificado, salvo quando indicado como reprodução registrada em documento local. Artefatos de resultados 7.4 existem, inclusive arquivos XLSX/CSV e arquivos compactados, mas não foram desempacotados nem correlacionados em detalhe com executáveis, parâmetros completos e commit produtor. Não foi encontrado nos clones um fluxo end-to-end de falha e recovery. Uma busca pública pontual confirma o PR #25 de suporte a NVM no Sniper, mas não equivale a uma revisão exaustiva de Issues/PRs nem dos históricos de todos os forks. Essa investigação externa permanece limitada.

Há também uma divergência nas instruções do repositório: `CLAUDE.md` e `.claude/rules/simulador-cpp.md` identificam C++23, enquanto `.claude/skills/sniper-codebase-investigation/SKILL.md` diz C++20. A base 9.0 deste checkout e a documentação geral apontam C++23; a linha da skill está desatualizada e não foi alterada nesta auditoria.

## Referências externas consultadas

- Kruger et al., “DONUTS: An efficient method for checkpointing in non-volatile memories”, CCPE 35(18), 2023, [DOI 10.1002/cpe.7574](https://doi.org/10.1002/cpe.7574). A página da editora apresenta resumo, data e disponibilidade dos dados.
- Kruger et al., “Using Logging-on-Write to Improve Non-Volatile Memory Checkpoints via Processing-in-Memory”, SBAC-PAD 2023, [PDF do artigo](https://cradrs.github.io/sbacpad2023/pdfs/sbacpad/s2p1.pdf).
- Kruger et al., “DONUTS: Um Eficiente Método de Checkpointing em Memórias Não Voláteis”, WSCAD 2021, [DOI 10.5753/wscad.2021.18517](https://doi.org/10.5753/wscad.2021.18517). Foi consultado o registro bibliográfico, não o texto integral.
- [PR #25 do Sniper: Added support for Non-Volatile Memory (NVM)](https://github.com/snipersim/snipersim/pull/25), aberto em 27/11/2024.

