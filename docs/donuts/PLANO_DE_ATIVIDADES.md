# AUDITORIA TÉCNICA E PLANEJAMENTO DA NOVA IMPLEMENTAÇÃO DO DONUTS — SNIPER 9.0

## 1. Objetivo

Realize uma auditoria técnica, engenharia reversa e investigação histórica completa das implementações do mecanismo de *crash consistency* DONUTS desenvolvidas sobre o Sniper 9.0.

O DONUTS, desenvolvido no contexto de uma pesquisa de doutorado, fundamenta-se em dois mecanismos principais:

1. **Checkpoint orientado pela política de substituição da cache:** utiliza decisões da política de substituição para determinar os momentos de realização de checkpoints.
2. **Logging baseado em In-Memory Processing:** utiliza processamento na própria hierarquia de memória para realizar operações de logging, buscando reduzir os custos adicionais das abordagens convencionais.

Existe uma implementação beta atual e versões anteriores disponíveis em repositórios do GitHub.

O objetivo é transformar esse histórico em uma base de conhecimento técnico que permita desenvolver uma nova implementação independente, partindo de uma instalação limpa e original do Sniper 9.0.

**Princípio fundamental:** não reproduza indiscriminadamente o código anterior. Investigue o que foi feito, valide o que está correto, identifique erros, aproveite os testes existentes e desenvolva uma solução tecnicamente fundamentada, mais robusta e eficiente.

Esta atividade é exclusivamente de análise, engenharia reversa e documentação. **Não modifique o código-fonte, os testes, as configurações, as branches ou os commits.** As únicas alterações permitidas são a criação ou atualização dos documentos solicitados.

---

## 2. Fontes de investigação

Investigue e correlacione as seguintes fontes:

### A. Sniper 9.0 original
- Identifique a versão, tag ou commit utilizado como referência.
- Compreenda sua arquitetura e os componentes envolvidos.
- Identifique precisamente as diferenças introduzidas pelo DONUTS.
- Localize os pontos de extensão e integração necessários para a nova implementação.

### B. Implementação beta atual
- Examine arquivos originais modificados e novos arquivos.
- Investigue classes, métodos, estruturas, interfaces, configurações, scripts e ferramentas.
- Reconstrua a integração entre componentes e os fluxos de execução.
- Identifique dependências, funcionalidades incompletas e problemas conhecidos.

### C. Repositórios anteriores do GitHub
Investigue, quando disponíveis:
- Repositórios, branches e tags.
- Histórico de commits.
- Pull Requests e Issues.
- Correções, regressões e funcionalidades abandonadas.
- Implementações experimentais.
- Discussões e decisões arquiteturais relevantes.

Utilize o histórico como fonte de conhecimento técnico, não como modelo obrigatório de implementação.

### D. Fundamentação científica
- Examine artigos, publicações e documentos técnicos disponíveis no projeto.
- Identifique requisitos, algoritmos, premissas, modelos de falhas e garantias esperadas.
- Confronte a proposta científica com o comportamento efetivamente implementado.
- Identifique eventuais divergências entre o mecanismo proposto e as implementações anteriores.

### E. Evidências experimentais
Examine testes, scripts, configurações, entradas, saídas, logs, relatórios e resultados existentes.

Identifique a versão do código associada a cada evidência sempre que possível.

Não invente informações sobre fontes inacessíveis. Registre explicitamente as limitações da investigação.

---

## 3. Auditoria da implementação beta

Compare detalhadamente a implementação atual com o Sniper 9.0 original.

Para cada modificação relevante, identifique:

- Arquivos e componentes envolvidos.
- Funcionamento original.
- Motivação da alteração.
- Implementação técnica.
- Classes, métodos e estruturas utilizados.
- Algoritmos e fluxo de execução.
- Integração com outros componentes.
- Dependências.
- Testes relacionados.
- Problemas, limitações e consequências.

Classifique cada funcionalidade como:

1. Implementada e validada.
2. Implementada, mas não validada.
3. Parcialmente implementada.
4. Apenas estruturada, sem funcionamento operacional.
5. Não implementada.
6. Implementada com problemas conhecidos.

Não considere uma funcionalidade concluída apenas porque existem estruturas de código, porque o projeto compila ou porque um teste executa sem apresentar erros.

### 3.1. Análise do mecanismo de checkpoint

Investigue especialmente:

- Integração com a política de substituição da cache.
- Identificação e tratamento dos eventos de substituição.
- Critérios de disparo dos checkpoints.
- Gerenciamento de dados e estados.
- Interação com a hierarquia de memória.
- Ordenação das operações.
- Sincronização.
- Persistência.
- Tratamento de falhas.
- Custos envolvidos na execução.

Reconstrua o fluxo completo, desde a identificação do evento que pode provocar um checkpoint até a conclusão do procedimento.

### 3.2. Análise do mecanismo de logging

Investigue especialmente:

- Organização e representação dos registros.
- Operações realizadas por In-Memory Processing.
- Integração com a hierarquia de memória.
- Fluxo de geração e atualização dos logs.
- Persistência e recuperação.
- Concorrência e ordenação.
- Interação com os checkpoints.
- Custos efetivamente eliminados ou reduzidos.

Reconstrua o fluxo completo do logging e identifique quais operações são realizadas pelo processador, quais são executadas na hierarquia de memória e quais dependem de mecanismos adicionais.

Não presuma que a utilização de In-Memory Processing elimina determinado custo sem identificar e demonstrar tecnicamente quais operações foram transferidas, evitadas ou reduzidas.

---

## 4. Investigação histórica: erros, acertos e melhorias

Analise criticamente as implementações anteriores disponíveis no GitHub.

Investigue:

- Bugs de lógica e algoritmos.
- Condições de corrida e problemas de sincronização.
- Gerenciamento de memória.
- Inconsistências de estado.
- Erros de integração.
- Problemas de persistência e recuperação.
- Violações das propriedades de crash consistency.
- Regressões funcionais e de desempenho.
- Problemas de compilação, configuração e execução.
- Decisões arquiteturais inadequadas.

Para cada problema relevante, registre:

1. Repositório, versão e commit, quando identificáveis.
2. Arquivos e componentes envolvidos.
3. Descrição do problema.
4. Evidências.
5. Causa raiz, quando comprovada.
6. Consequências técnicas.
7. Correções encontradas em versões posteriores.
8. Testes utilizados para verificar as correções.
9. Como evitar a repetição do problema.

Diferencie:
- Bugs comprovados.
- Problemas identificados por inspeção estática.
- Riscos técnicos.
- Hipóteses ainda não verificadas.

Avalie também as soluções anteriores, classificando-as como:

- Tecnicamente corretas e aproveitáveis.
- Corretas, mas passíveis de melhoria.
- Inadequadas e que devem ser substituídas.
- Incorretas e que devem ser descartadas.
- Inconclusivas e que exigem investigação adicional.

Toda classificação deve possuir justificativa técnica e evidências.

Não descarte uma solução apenas por ser antiga, nem a preserve apenas por já estar implementada.

O objetivo é compreender por que cada decisão foi tomada, quais consequências produziu e qual conhecimento deve orientar a nova implementação.

---

## 5. Correção do mecanismo: estados, invariantes e falhas

Esta etapa é fundamental. Não limite a auditoria à identificação de funcionalidades ou à inspeção isolada de métodos.

Reconstrua formalmente o comportamento do mecanismo DONUTS, identificando seus estados, transições, eventos e invariantes.

### 5.1. Modelo de estados

Construa um modelo de estados do mecanismo, contemplando, conforme aplicável:

- Estado normal de execução.
- Preparação do checkpoint.
- Execução do checkpoint.
- Conclusão do checkpoint.
- Geração e atualização de logs.
- Persistência de dados e metadados.
- Estados intermediários de logging.
- Recuperação após falhas.
- Retorno à execução normal.

Não presuma antecipadamente que esses sejam todos os estados necessários. Identifique os estados reais a partir dos artigos, do projeto e do código.

Para cada estado, descreva:

- Condições de entrada.
- Dados e metadados relevantes.
- Operações permitidas.
- Alterações no estado volátil.
- Alterações no estado persistente.
- Condições de saída.
- Transições possíveis.
- Comportamento esperado diante de uma falha.

Apresente um diagrama de estados ou representação equivalente que facilite a compreensão.

### 5.2. Invariantes de consistência

Identifique as propriedades que devem ser preservadas durante a execução, o checkpoint, o logging, a persistência e a recuperação.

Para cada invariante, informe:

- Definição.
- Justificativa.
- Requisito científico ou arquitetural relacionado.
- Estados nos quais deve ser verdadeiro.
- Operações que podem afetá-lo.
- Como verificá-lo.
- Evidências existentes.
- Situação da implementação beta.

Não invente garantias de atomicidade, ordenação, persistência ou recuperação.

### 5.3. Análise de cenários de falha

Investigue cenários como:

- Falha antes do início de um checkpoint.
- Falha durante sua execução.
- Falha após o checkpoint e antes da conclusão de operações subsequentes.
- Falha durante a geração ou atualização de logs.
- Falha durante a persistência.
- Falha durante a recuperação.
- Operações concorrentes com checkpoints ou logging.
- Reordenação de operações.
- Divergências entre estado volátil e persistente.
- Reinicialização após interrupções em estados intermediários.

Para cada cenário:

1. Descreva o estado inicial.
2. Identifique as operações executadas.
3. Determine quais dados podem estar persistidos ou perdidos.
4. Identifique o estado possível no momento da falha.
5. Descreva o comportamento esperado na recuperação.
6. Verifique os invariantes envolvidos.
7. Analise o comportamento efetivo do código.
8. Identifique testes ou evidências disponíveis.
9. Classifique o resultado como validado, não validado, incorreto ou inconclusivo.

Quando não houver informações suficientes, registre a lacuna e indique como ela poderia ser investigada.

Não confunda ausência de evidência com evidência de ausência.

---

## 6. Aproveitamento dos testes e experimentos existentes

**Prioridade: aproveitar o conhecimento experimental já produzido e evitar execuções desnecessárias, especialmente simulações demoradas ou computacionalmente caras.**

Antes de executar qualquer teste, faça um inventário dos testes e experimentos existentes.

Inclua:

- Testes automatizados.
- Scripts Python, C++, shell e outras linguagens.
- Testes unitários e de integração.
- Simulações completas.
- Experimentos de desempenho.
- Testes de falhas e recuperação.
- Configurações, entradas e saídas.
- Logs, relatórios e resultados documentados.

### 6.1. Inventário e rastreabilidade

Para cada teste, registre:

- Identificador e localização.
- Objetivo e funcionalidade avaliada.
- Requisito relacionado.
- Versão e commit do código utilizado.
- Configurações e parâmetros.
- Comando de execução.
- Resultado esperado.
- Resultado efetivamente observado.
- Logs e evidências disponíveis.
- Reprodutibilidade.
- Limitações conhecidas.

Correlacione testes de diferentes versões, identificando quais requisitos já foram investigados e quais resultados podem ser aproveitados.

### 6.2. Reutilização dos resultados

Adote as seguintes regras:

1. Não execute novamente testes confiáveis, completos e aplicáveis à mesma implementação e configuração.
2. Reutilize logs, relatórios, métricas e resultados existentes.
3. Identifique testes equivalentes para evitar execuções redundantes.
4. Aproveite scripts existentes sempre que forem tecnicamente válidos.
5. Preserve configurações e parâmetros necessários à reprodução.
6. Preserve resultados negativos e experimentos malsucedidos.
7. Não repita experimentos caros apenas para confirmar resultados já comprovados.

### 6.3. Validade das evidências

**Não confunda reutilizar testes com reutilizar conclusões.**

Um teste executado sobre a implementação beta não comprova automaticamente a correção de uma nova implementação.

Classifique as evidências como:

- Reutilizáveis como evidência histórica.
- Reutilizáveis diretamente para a mesma implementação e configuração.
- Reutilizáveis parcialmente.
- Necessitam de revalidação.
- Insuficientes.

Mantenha a rastreabilidade entre teste, versão do código, requisito, configuração, resultado, evidência e validade para a futura implementação.

### 6.4. Quando repetir testes

Repita somente quando houver justificativa técnica:

- Resultados ausentes ou inconclusivos.
- Evidências inconsistentes.
- Versão do código desconhecida.
- Alterações relevantes que invalidem resultados anteriores.
- Necessidade de verificar uma correção.
- Requisito importante sem cobertura.
- Necessidade de comparação quantitativa.

Antes de qualquer execução, explique:
- Por que ela é necessária.
- Qual dúvida pretende resolver.
- Qual resultado será considerado suficiente.
- Qual o custo potencial.

Priorize testes rápidos e específicos. Evite simulações completas quando verificações menores forem suficientes.

**Não execute baterias de testes por rotina.** Cada execução deve possuir objetivo verificável e produzir informação nova.

### 6.5. Plano de validação futura

Identifique lacunas de cobertura e proponha testes para a nova implementação, incluindo, conforme necessário:

- Testes unitários.
- Testes de integração.
- Testes de regressão.
- Persistência.
- Falhas simuladas em diferentes estados.
- Recuperação.
- Concorrência.
- Consistência dos dados.
- Desempenho e overhead.

Relacione cada teste aos requisitos e invariantes que deverá verificar.

---

## 7. Matriz de requisitos e estado atual

Construa uma matriz relacionando requisitos científicos e arquiteturais com a implementação e suas evidências.

Utilize, no mínimo, os seguintes campos:

| Requisito | Origem | Implementação | Estado | Evidências/testes | Problemas | Trabalho pendente |
|---|---|---|---|---|---|---|

A origem deve identificar se o requisito deriva de publicação científica, documentação do Sniper, decisão arquitetural ou necessidade de integração.

A matriz deve permitir identificar:

- O que foi implementado.
- O que foi validado.
- O que está implementado, mas não validado.
- O que está incompleto.
- O que está incorreto.
- O que não foi implementado.
- O que não pode ser determinado.

Apresente um percentual de conclusão somente se existir método de cálculo objetivo, critérios explícitos e justificativa para a ponderação dos requisitos.

Não utilize percentuais estimados apenas pela quantidade de arquivos, classes ou tarefas concluídas.

---

## 8. Plano incremental de desenvolvimento

Elabore um roteiro tecnicamente consistente para a nova implementação.

Organize as atividades respeitando dependências e priorizando correção arquitetural.

Para cada tarefa, informe:

1. Identificador único.
2. Objetivo.
3. Justificativa técnica.
4. Requisito atendido.
5. Componentes envolvidos.
6. Arquivos ou módulos previstos.
7. Estratégia de implementação.
8. Dependências.
9. Riscos.
10. Testes necessários.
11. Testes existentes que poderão ser reutilizados.
12. Critérios objetivos de conclusão.
13. Resultado esperado.

Considere etapas como:

- Preparação da base limpa.
- Integração com a arquitetura original.
- Estruturas fundamentais.
- Checkpoint.
- Logging.
- Integração dos mecanismos.
- Persistência.
- Recuperação após falhas.
- Testes de correção.
- Avaliação de desempenho.

Adapte a sequência às dependências reais encontradas.

Decomponha tarefas grandes em unidades menores, implementáveis e verificáveis independentemente.

O plano deverá ser suficientemente detalhado para orientar futuras sessões de IA sem exigir nova investigação do histórico.

---

## 9. Arquitetura e otimizações da nova versão

Proponha uma arquitetura independente da beta, fundamentada nos requisitos científicos e nas descobertas da auditoria.

Identifique:

- Decisões que devem ser preservadas.
- Decisões que precisam ser revistas.
- Abordagens que devem ser descartadas.
- Componentes que devem ser redesenhados.
- Interfaces e pontos de integração com o Sniper.
- Melhorias de modularidade e baixo acoplamento.
- Simplificações arquiteturais.
- Oportunidades de otimização.

Avalie especialmente:

- Eficiência dos algoritmos.
- Estruturas de dados.
- Operações desnecessárias.
- Cópias de dados.
- Comunicação entre componentes.
- Overhead de checkpoint e logging.
- Gerenciamento de estados.
- Facilidade de manutenção e testes.

Para cada melhoria, apresente:

1. Problema identificado.
2. Solução proposta.
3. Justificativa técnica.
4. Benefícios esperados.
5. Riscos e limitações.
6. Impacto na correção.
7. Como medir os resultados.

**A correção e as garantias de crash consistency têm prioridade absoluta sobre desempenho.** Nenhuma otimização deve comprometer a integridade ou a recuperação dos dados.

Não recomende uma solução apenas porque ela já foi utilizada anteriormente. Justifique tecnicamente as decisões e diferencie requisitos indispensáveis, recomendações arquiteturais e melhorias opcionais.

### 9.1. Separação entre diagnóstico e solução

Siga obrigatoriamente esta ordem:

1. Reconstrua o comportamento atual.
2. Identifique problemas e divergências.
3. Demonstre as evidências.
4. Determine os requisitos não atendidos.
5. Analise alternativas.
6. Proponha a arquitetura futura.

Não utilize uma solução proposta como justificativa para declarar que a implementação anterior estava incorreta. O diagnóstico deve ser fundamentado independentemente da solução recomendada.

---

## 10. Engenharia reversa e reconstrução independente

Crie um histórico completo das modificações da beta em relação ao Sniper 9.0 original.

Para cada alteração relevante, documente:

1. Identificador e título.
2. Arquivos envolvidos.
3. Funcionamento original.
4. Motivação.
5. Descrição técnica.
6. Classes, métodos e estruturas.
7. Algoritmos e fluxo de execução.
8. Integração e dependências.
9. Testes e resultados.
10. Limitações e problemas.
11. Decisões aproveitáveis ou descartáveis.
12. Instruções detalhadas para reconstrução.
13. Critérios de validação.

As instruções devem permitir implementar cada funcionalidade em uma instalação limpa do Sniper 9.0, sem depender da interpretação direta do código beta.

Diferencie alterações:
- Funcionais.
- Auxiliares.
- Experimentais.
- Corretivas.
- Abandonadas.

Não se limite a descrever quais linhas foram modificadas. Explique o motivo da alteração, o funcionamento pretendido, os componentes afetados e as consequências arquiteturais.

O histórico explica o que foi feito; a arquitetura proposta determina o que deve ser feito.

---

## 11. Confronto com a literatura científica

Verifique a coerência entre a proposta do DONUTS, os trabalhos científicos e as implementações anteriores.

Para cada afirmação científica relevante:

- Identifique a publicação de origem.
- Registre o requisito, algoritmo ou propriedade descrita.
- Explique sua relação com o mecanismo.
- Verifique como aparece na implementação.
- Identifique divergências, adaptações e omissões.
- Registre limitações da comparação.

Diferencie explicitamente quatro perspectivas:

1. **Comportamento cientificamente especificado:** o que os artigos e documentos efetivamente descrevem.
2. **Comportamento esperado pelo projeto:** o que a implementação pretende oferecer.
3. **Comportamento observado:** o que o código e os experimentos demonstram.
4. **Comportamento recomendado:** o que deverá ser desenvolvido na nova implementação.

Não atribua aos artigos funcionalidades que eles não descrevem.

Não invente resultados, algoritmos, garantias ou justificativas.

Quando a literatura não fornecer informações suficientes, registre a lacuna em vez de preenchê-la por suposição.

---

## 12. Documentos a produzir

Crie os documentos abaixo em um diretório específico para a documentação da auditoria.

### `README.md` — Visão geral
- Escopo e objetivos.
- Fontes e versões investigadas.
- Resumo dos resultados.
- Estado atual do DONUTS.
- Principais descobertas.
- Referências aos demais documentos.

### `IMPLEMENTATION_HISTORY.md` — Engenharia reversa
- Comparação com o Sniper original.
- Histórico detalhado das modificações.
- Fluxos de execução.
- Instruções para reconstrução independente.

### `HISTORICAL_ANALYSIS.md` — Análise histórica
- Repositórios e versões.
- Bugs, regressões e correções.
- Soluções validadas e descartadas.
- Decisões arquiteturais.
- Lições aprendidas.

### `TESTING_AND_LESSONS.md` — Testes e experimentos
- Inventário de testes.
- Resultados e evidências existentes.
- Testes reutilizáveis.
- Limitações.
- Lacunas de cobertura.
- Testes que precisam ser repetidos e justificativas.
- Estratégia de validação futura.

### `DEVELOPMENT_PLAN.md` — Plano de desenvolvimento
- Atividades incrementais.
- Dependências.
- Prioridades.
- Riscos.
- Testes.
- Critérios de conclusão.

### `CLEAN_REIMPLEMENTATION.md` — Nova arquitetura
- Requisitos.
- Arquitetura proposta.
- Estados e transições do mecanismo.
- Invariantes.
- Decisões técnicas.
- Melhorias e otimizações.
- Estratégia de implementação e validação.

### `REQUIREMENTS_TRACEABILITY.md` — Rastreabilidade
- Relação entre requisitos científicos, funcionalidades, código, problemas, testes, evidências e atividades futuras.

Mantenha referências cruzadas entre os documentos e evite duplicação desnecessária. Cada informação deve possuir um documento principal de referência.

Utilize identificadores consistentes para requisitos, funcionalidades, testes, problemas e atividades.

---

## 13. Método de execução

Siga esta sequência de trabalho:

1. Identifique a estrutura do projeto e as versões do Sniper disponíveis.
2. Localize e compare a implementação beta com o Sniper 9.0 original.
3. Identifique os repositórios históricos e reconstrua sua evolução.
4. Examine os artigos e documentos científicos.
5. Faça o inventário dos testes e experimentos existentes.
6. Reconstrua os fluxos completos de checkpoint e logging.
7. Modele os estados e as transições do mecanismo.
8. Identifique e avalie os invariantes de consistência.
9. Analise os cenários de falha e recuperação.
10. Identifique problemas, lacunas e divergências.
11. Construa a matriz de requisitos e evidências.
12. Proponha a arquitetura independente.
13. Elabore o plano incremental com critérios de aceitação.
14. Produza e revise os documentos.

**Não antecipe a proposta arquitetural antes de concluir o diagnóstico.** As recomendações devem decorrer das evidências e dos requisitos identificados.

Se a investigação for extensa, divida-a em etapas, mantendo registro do progresso e das fontes examinadas.

Não declare a auditoria concluída enquanto houver fontes relevantes não examinadas sem registrar suas limitações.

---

## 14. Regras de rigor e confiabilidade

Durante todo o trabalho:

- Não invente informações, resultados, funcionalidades ou evidências.
- Diferencie fatos, inferências e hipóteses.
- Identifique versões, commits e configurações sempre que possível.
- Fundamente conclusões em código, testes ou publicações.
- Não considere compilação como prova de correção.
- Não considere execução bem-sucedida como prova de crash consistency.
- Não confunda ausência de evidência com evidência de ausência.
- Não confunda implementação parcial com implementação completa.
- Não confunda resultados históricos com validação da nova implementação.
- Não repita testes válidos sem necessidade.
- Não descarte resultados negativos.
- Não reproduza automaticamente implementações anteriores.
- Não proponha otimizações sem justificativa técnica.
- Preserve a rastreabilidade dos requisitos.
- Não modifique código-fonte, testes, configurações, branches ou commits.
- Não realize operações destrutivas.
- Limite as alterações à criação ou atualização dos documentos solicitados.

Sempre indique a localização precisa das evidências: arquivos, funções, trechos de código, commits, testes e publicações.

Quando uma informação não puder ser verificada, declare explicitamente essa limitação e indique o que seria necessário para investigá-la.

Antes de finalizar:

1. Verifique a consistência entre os documentos.
2. Verifique a validade das referências.
3. Confira se as conclusões possuem evidências.
4. Confira se os requisitos relevantes possuem estado identificado.
5. Confira se as atividades possuem critérios objetivos de aceitação.
6. Confira se os testes e resultados estão associados às versões corretas.
7. Confira se a documentação permite reconstruir o conhecimento sem depender da implementação beta.

---

## 15. Resultado esperado

Ao final, deverá existir uma base de conhecimento técnico capaz de responder, com evidências:

1. O que o DONUTS propõe cientificamente?
2. O que foi implementado nas versões anteriores?
3. Como cada funcionalidade foi desenvolvida?
4. Quais erros e bugs foram encontrados?
5. Quais soluções estão corretas e podem ser aproveitadas conceitualmente?
6. Quais abordagens devem ser descartadas ou aprimoradas?
7. Quais estados, transições e invariantes definem o funcionamento do mecanismo?
8. Quais cenários de falha foram investigados e quais propriedades precisam ser garantidas?
9. Quais testes já foram realizados e quais resultados podem ser reutilizados?
10. O que ainda falta implementar?
11. Qual arquitetura deve orientar a nova implementação?
12. Em qual sequência o desenvolvimento deverá ocorrer?
13. Como reconstruir e validar o DONUTS em uma base limpa?

A documentação deverá permitir que outro desenvolvedor ou agente de IA implemente a nova versão sem precisar redescobrir o histórico, repetir experimentos já realizados ou cometer erros anteriormente identificados.

**Objetivo final: preservar o conhecimento, reutilizar as evidências, eliminar retrabalho e desenvolver uma implementação do DONUTS mais correta, robusta, testável e eficiente do que as tentativas anteriores.**