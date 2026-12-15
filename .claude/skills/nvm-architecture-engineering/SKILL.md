---
name: nvm-architecture-engineering
description: Projeta e implementa no Sniper 9.0 funcionalidades de NVM e de crash consistency — modelos de tempo da NVM, controlador de memória com log/PIM, write buffer, épocas e checkpoint, políticas de substituição (LRU-R), mensagens de coerência, Epoch Predictor, PiCL e NVOverlay — inclusive portando o que o autor já implementou nas versões 7.4/8.1. Use ao projetar ou codificar qualquer parte do mecanismo.
---

# Projetar e implementar o mecanismo

## 1. Especificar antes de projetar
Para o componente, escreva com a fonte de cada item (seção da tese, artigo ou decisão do autor):
gatilho, estados e transições, eventos, parâmetros (unidade, domínio e padrão), invariantes,
ordem de persistência e comportamento em falha. Lacuna = pergunta ao autor, nunca suposição.
- "Sem custo adicional" (*logging* via PIM) não significa latência nula: defina o que é ou não
  contabilizado (canal, banco de *log*, fila interna, energia, gravações nas células) e torne isso
  verificável por estatística.
- Não declare atomicidade, durabilidade ou recuperação sem implementação e teste que as demonstrem.

## 2. Reaproveitar o que já existe
`docs/donuts/INVENTARIO.md` diz onde cada componente opera e quais defeitos tem. O código antigo é
ponto de partida, não verdade:
- isole o *diff* do autor (skill `sniper-codebase-investigation`) e não traga arquivos inteiros do
  upstream antigo;
- confira cada assinatura no 9.0 (ex.: `getDataFromDram(..., is_metadata)`, `DramPerfModel(..., suffix)`,
  *hooks* com ponteiro de função);
- corrija os defeitos conhecidos do componente, cada um com o teste que o reproduz.

## 3. Projeto no simulador
- **Mecanismo × política:** o mecanismo (épocas, *commit*, *log*) não deve depender de uma política
  específica (LRU-R, LoR/LoW, preditor); a política entra por fábrica ou interface configurável.
- **Caminho completo:** origem → hierarquia de cache → coerência → controlador → fila → NVM → retorno →
  estatísticas. Cubra leituras, escritas, *writebacks*, *commits*, *flushes* e *fences* (só os que o modelo
  e a especificação suportam) e a concorrência entre núcleos.
- **Tempo:** o subsistema de memória recebe acessos fora de ordem ("fluffy time",
  `https://snipersim.org/w/Causality`). Filas e recursos compartilhados usam os modelos de fila
  existentes (`QueueModel`), sem supor chegada ordenada. Eventos periódicos vêm de `HOOK_PERIODIC` /
  `HOOK_PERIODIC_INS`, verificados nas barreiras globais.
- **Dados:** o Sniper só guarda conteúdo com a injeção de falhas ligada. Se o requisito envolver valores
  (ordem *log* antes do dado, recuperação), modele um estado-sombra num modo de teste.
- **Configuração:** tudo que é parâmetro fica em seção própria do `.cfg`, lido uma vez no construtor e
  validado com `LOG_ASSERT_ERROR`, com padrão que preserva o baseline. Nada de constantes mágicas.
- **Hardware × instrumentação:** marque no código e no relatório o que é estrutura proposta (custa área,
  latência e energia) e o que é observação do simulador (*snapshot*, estatística, *hook*).
- **Integração mínima:** subclasse, fábrica, *hook* ou chave de configuração. Edite um arquivo do upstream
  só quando não houver ponto de extensão, com a menor mudança possível. Código do projeto fica em
  `common/crash_consistency/` (ou em diretório próprio equivalente), com headers de nome único.

## 4. Entregar
Plano aprovado → teste que falha → implementação → skill `simulation-validation` → atualização do
`INVENTARIO.md` (estado, commit e defeitos resolvidos). Quando houver resultado publicado comparável,
rode a configuração equivalente e explique cada diferença (defeito corrigido, modelo do 9.0 ou
parâmetro), sem ajustar o modelo para "bater".
