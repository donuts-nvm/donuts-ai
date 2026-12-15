#!/usr/bin/env python3
"""Compara as estatísticas de duas execuções do Sniper (sim.stats.sqlite3).

  compare_stats.py DIR_A DIR_B                  igualdade exata no intervalo roi-begin:roi-end
  compare_stats.py DIR_A DIR_B --region start:stop --tol 0.01 --only dram,L3
  compare_stats.py DIR_A DIR_B --ignore 'nvm.,epoch.'

DIR é o diretório de saída do run-sniper (aceita DIR/simulation/). Os valores são as
diferenças (fim - início) da região, por objeto.métrica[núcleo]. Métricas que só existem
em um lado são listadas à parte: é o esperado quando o código novo registra contadores
novos. Sai com 1 se alguma métrica comum diferir além da tolerância relativa.
"""
import argparse, os, sqlite3, sys

def find_db(d):
    for c in (d, os.path.join(d, "simulation")):
        p = os.path.join(c, "sim.stats.sqlite3")
        if os.path.exists(p):
            return p
    sys.exit(f"sim.stats.sqlite3 não encontrado em {d}")

def load(d, begin, end):
    con = sqlite3.connect(f"file:{find_db(d)}?mode=ro", uri=True)
    try:
        pref = dict(con.execute("SELECT prefixname, prefixid FROM prefixes"))
        for p in (begin, end):
            if p not in pref:
                sys.exit(f"{d}: região '{p}' ausente; há {sorted(pref)}")
        names = {i: f"{o}.{m}" for i, o, m in con.execute("SELECT nameid, objectname, metricname FROM names")}
        def snap(p):
            return {(names[n], c): v for n, c, v in
                    con.execute("SELECT nameid, core, value FROM `values` WHERE prefixid=?", (pref[p],))}
        a, b = snap(begin), snap(end)
        return {k: b[k] - a.get(k, 0) for k in b}
    finally:
        con.close()

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a"); ap.add_argument("b")
    ap.add_argument("--region", default="roi-begin:roi-end")
    ap.add_argument("--tol", type=float, default=0.0, help="tolerância relativa (0 = exata)")
    ap.add_argument("--only", default="", help="prefixos de objeto a incluir, separados por vírgula")
    ap.add_argument("--ignore", default="time.walltime", help="prefixos objeto.métrica a excluir, separados por vírgula (padrão: tempo do host)")
    ap.add_argument("--max", type=int, default=40, help="máximo de diferenças listadas")
    o = ap.parse_args()
    begin, end = o.region.split(":")
    A, B = load(o.a, begin, end), load(o.b, begin, end)
    only = [p for p in o.only.split(",") if p]; ign = [p for p in o.ignore.split(",") if p]
    keep = lambda k: (not only or any(k[0].startswith(p) for p in only)) and not any(k[0].startswith(p) for p in ign)
    common = sorted(k for k in A.keys() & B.keys() if keep(k))
    diffs = []
    for k in common:
        x, y = A[k], B[k]
        rel = abs(y - x) / max(abs(x), 1)
        if rel > o.tol:
            diffs.append((rel, k, x, y))
    diffs.sort(key=lambda t: -t[0])
    for rel, (name, core), x, y in diffs[:o.max]:
        print(f"DIFF {name}[{core}]: {x} -> {y} ({rel:+.4%})")
    for side, ks in (("só em A", A.keys() - B.keys()), ("só em B", B.keys() - A.keys())):
        ks = sorted(k for k in ks if keep(k))
        if ks:
            print(f"{side}: {len(ks)} métricas, ex.: " + ", ".join(f"{n}[{c}]" for n, c in ks[:8]))
    print(f"{len(common)} métricas comparadas na região {o.region}; {len(diffs)} diferem (tol={o.tol})")
    return 1 if diffs else 0

if __name__ == "__main__":
    sys.exit(main())
