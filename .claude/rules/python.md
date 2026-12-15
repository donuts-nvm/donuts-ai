---
paths:
  - "**/*.py"
  - "run-sniper"
  - "record-trace"
---

# Python (3.13 no host; scripts do Sniper e do projeto)

- Biblioteca padrão primeiro (`argparse`, `pathlib`, `sqlite3`, `subprocess.run(..., check=True)`).
  Dependência nova só com justificativa (custo, licença, portabilidade).
- Estatísticas: leia `sim.stats.sqlite3` ou use `tools/sniper_lib.py`/`sniper_stats.py`; não faça
  *parsing* do texto de `sim.out`.
- Funções puras e testáveis, `main()` que devolve código de saída significativo, *type hints* nas
  interfaces e arquivos e conexões fechados com `with`.
- Volume grande: iteradores e agregação em SQL, sem carregar tudo em memória.
- Siga o estilo do script editado. Os scripts de *hooks* (`scripts/*.py`) rodam dentro do simulador,
  pelo módulo `sim`: confira a API em `common/scripting/` antes de usá-la.
