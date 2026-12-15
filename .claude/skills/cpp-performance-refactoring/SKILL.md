---
name: cpp-performance-refactoring
description: Revisa, refatora e otimiza código C++ e Python do simulador (implementações do autor ou novas) quanto a correção, fidelidade à tese, desempenho da simulação e engenharia de software — achados com cenário concreto, mudanças que preservam o comportamento e ganhos medidos. Use quando pedirem revisão, análise, auditoria, refatoração, otimização ou melhoria de qualidade de um componente, diff ou repositório antigo.
---

# Revisar, refatorar e otimizar

## Análise
Cada achado tem: local (`arquivo:linha`), defeito, **cenário concreto** (entrada e estado que levam à
saída errada) e evidência (reproduzido ou lido). Sem cenário, é suspeita: rotule-a assim. Prioridade:
1. **Correção:** lógica, contadores nunca atualizados, variável não inicializada, UB (`reinterpret_cast`,
   *overflow* com sinal, índice fora do limite, tempo de vida), corrida entre núcleos, *wrap* de
   `SubsecondTime`.
2. **Fidelidade:** compare passo a passo com a seção da tese; pode ser o texto que está errado, então pergunte.
3. **Isolamento do baseline:** prove com `compare_stats.py` (skill `simulation-validation`).
4. **Desempenho da simulação:** custo no caminho crítico.
5. **Engenharia:** acoplamento, duplicação, código morto ou comentado, *diff* desnecessário no upstream.
Depois, `/code-review` no *diff* e `/simplify` para limpeza; os achados deles também precisam de cenário.

## Padrões e desempenho
As convenções de C++ e Python estão em `.claude/rules/simulador-cpp.md` e `.claude/rules/python.md`; aplique-as
como critério de revisão. Além delas:
- **Meça:** tempo de parede do replay (mediana de ≥ 3 execuções), `run-sniper --profile` ou `perf`, antes e
  depois, com a mesma configuração. Otimização sem medida é hipótese; não troque clareza por
  micro-otimização sem ganho medido.
- Ataque primeiro a complexidade (varredura O(n) por evento → contador incremental), depois a alocação e as
  cópias, e por último a micro-otimização.

## Refatoração
Proponha antes, numa lista por impacto × risco, e aplique só o que o autor aprovar. Refatoração não muda
comportamento: o replay dá estatísticas **idênticas** antes e depois. Uma correção de defeito vai em
passo separado, com o teste que a reproduz e a diferença esperada nas estatísticas, explicada. Achados em
código antigo vão para o `INVENTARIO.md`.
