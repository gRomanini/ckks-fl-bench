#!/usr/bin/env python3
"""Write the appendix tables (LaTeX) from the result CSVs.

Usage: make_appendix.py <results_dir> <out.tex> <micro_csv> <mk_csv> <net_csv> [main_table.tex]

Note: this script was written with the help of an AI assistant. It does not run or
change any measurement. It only reads the result CSVs, which were produced earlier by
the benchmarks, and formats them as LaTeX tables. The derived columns (medians, ratios,
network share and model prediction) are plain arithmetic over those recorded values.
"""
import csv
import statistics as st
import sys
from collections import defaultdict

res, out, micro_f, mk_f, net_f = sys.argv[1:6]
PROFILES = {"none": (0, 0), "r100": (100, 1), "r20": (20, 10), "r5": (5, 25), "r1": (1, 50)}
PLABEL = {"none": "Sem limitação", "r100": "R100", "r20": "R20", "r5": "R5", "r1": "R1"}
ETA = 66 / 1448


def num(x, nd):
    return f"{x + 1e-9:.{nd}f}".replace(".", ",")


def dim(d):
    return f"{d:,}".replace(",", ".")


def read(name):
    with open(f"{res}/{name}") as f:
        return list(csv.DictReader(f))


lines = [r"\chapter{\label{ap:dados}Dados complementares}", "",
         "Este apêndice reúne as medições que sustentam as faixas citadas no "
         r"Capítulo~\ref{chap:resultados} e que não aparecem nas tabelas daquele capítulo, "
         "além das medidas de dispersão das primitivas e das operações multiparte.", ""]

net = defaultdict(list)
for r in read(net_f):
    net[(r["profile"], r["mode"], int(r["model_dim"]), int(r["num_clients"]))].append(r)


def med(k, c):
    return st.median(float(r[c]) for r in net[k])


for mode, title, n_msg in (("single", "chave única", 4), ("threshold", "chave coletiva", 6)):
    lines += [r"\begin{table}[htb!]", r"\centering", r"\small",
              r"\caption{\label{tab:ap-rede-" + mode + "}Rodadas de ponta a ponta no modo de " + title +
              r": mediana, mínimo e máximo das cinco rodadas registradas, parcela de rede, "
              r"$(T - T_0)/T$, e previsão da Equação~\eqref{eq:modelo-rede}. Tempos em segundos.}",
              r"\begin{tabular}{rrlrrrrrr}", r"\toprule",
              r"$d$ & $K$ & Perfil & Mediana & Mínimo & Máximo & Rede (\%) & Previsto & Erro (\%) \\",
              r"\midrule"]
    for d, k in ((7850, 3), (7850, 5), (7850, 10), (100000, 5)):
        t0 = med(("none", mode, d, k), "total_ms") / 1e3
        for p in PROFILES:
            key = (p, mode, d, k)
            if key not in net:
                continue
            ts = [float(r["total_ms"]) / 1e3 for r in net[key]]
            t = st.median(ts)
            if p == "none":
                frac, pred, err = "---", "---", "---"
            else:
                v = sum(med(key, c) for c in ("bytes_up", "bytes_aggregate_down",
                                              "bytes_partial_up", "bytes_model_down")) / k
                rate, delay = PROFILES[p]
                pr = t0 + n_msg * delay / 1e3 + 8 * v * (1 + ETA) / (rate * 1e6)
                frac, pred, err = num(100 * (1 - t0 / t), 1), num(pr, 3), num(100 * (pr - t) / t, 1)
            lines.append(f"{dim(d)} & {k} & {PLABEL[p]} & {num(t, 3)} & {num(min(ts), 3)} & "
                         f"{num(max(ts), 3)} & {frac} & {pred} & {err} \\\\")
        lines.append(r"\addlinespace")
    lines[-1] = r"\bottomrule"
    lines += [r"\end{tabular}", r"\end{table}", ""]

OPS = [("KeyGen", "Geração do par de chaves"), ("RelinKeyGen", "Geração da chave de relinearização"),
       ("Encode", "Codificação"), ("Encrypt", "Cifragem"), ("Decrypt", "Decifragem (com decodificação)"),
       ("EvalMultScalar", "Multiplicação por escalar"), ("EvalAdd", "Adição"),
       ("EvalMult", r"Multiplicação ct$\times$ct")]
MK = [("joint_keygen", "Geração de chave coletiva (encadeada)"),
      ("encrypt_joint", "Cifragem sob a chave conjunta"),
      ("partial_decrypt_lead", "Decifragem parcial (primeiro dispositivo)"),
      ("partial_decrypt_main", "Decifragem parcial (demais dispositivos)"),
      ("fusion", "Fusão"),
      ("collaborative_decrypt_total", "Decifragem colaborativa (trabalho total)"),
      ("decrypt_singlekey_ref", "Decifragem de chave única (referência)")]
mk = read(mk_f)
import glob as _glob
with open(sorted(_glob.glob(f"{res}/singlethread/mk_*.csv"))[-1]) as _f:
    mk1 = list(csv.DictReader(_f))


def mk_val(rows, op, n, col="median_ms"):
    return float(next(x for x in rows if x["operation"] == op and x["num_devices"] == n)[col])


for rows, label, cond in ((mk1, "tab:ap-mk-uma-thread", r"com uma \textit{thread}"),
                          (mk, "tab:ap-mk", r"com oito \textit{threads}")):
    lines += [r"\begin{table}[htb!]", r"\centering", r"\footnotesize", r"\setlength{\tabcolsep}{3.5pt}",
              r"\caption{\label{" + label + r"}Mediana e desvio-padrão das operações multiparte de "
              r"chave coletiva " + cond + r" ($N=2^{14}$), em milissegundos.}",
              r"\begin{tabular}{lrrrrrr}", r"\toprule",
              r" & \multicolumn{2}{c}{3 disp.} & \multicolumn{2}{c}{5 disp.} & \multicolumn{2}{c}{10 disp.} \\",
              r"\cmidrule(lr){2-3}\cmidrule(lr){4-5}\cmidrule(lr){6-7}",
              r"Operação & Mediana & Desvio & Mediana & Desvio & Mediana & Desvio \\", r"\midrule"]
    for op, name in MK:
        cells = []
        for n in ("3", "5", "10"):
            cells += [num(mk_val(rows, op, n), 1), num(mk_val(rows, op, n, "stddev_ms"), 1)]
        lines.append(f"{name} & " + " & ".join(cells) + r" \\")
    lines += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]


def mk_main_table():
    """Multiparty costs with one and with eight threads, for the main text."""
    rows = [("Geração de chave coletiva (encadeada)", lambda r, n: mk_val(r, "joint_keygen", n)),
            ("Cifragem sob a chave conjunta", lambda r, n: mk_val(r, "encrypt_joint", n)),
            ("Decifragem parcial (por dispositivo)", lambda r, n: mk_val(r, "partial_decrypt_main", n)),
            ("Fusão", lambda r, n: mk_val(r, "fusion", n)),
            ("Decifragem colaborativa (latência)",
             lambda r, n: mk_val(r, "partial_decrypt_main", n) + mk_val(r, "fusion", n)),
            ("Decifragem colaborativa (trabalho total)",
             lambda r, n: mk_val(r, "collaborative_decrypt_total", n)),
            ("Decifragem de chave única (referência)",
             lambda r, n: mk_val(r, "decrypt_singlekey_ref", n))]
    o = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4.5pt}",
         r"\caption{\label{tab:mk}Custo mediano das operações multiparte de chave coletiva "
         r"($N=2^{14}$, máquina de referência x86) com uma e com oito \textit{threads}, em "
         r"milissegundos. As Tabelas~\ref{tab:ap-mk-uma-thread} e~\ref{tab:ap-mk} trazem os "
         r"desvios-padrão.}",
         r"\begin{tabular}{lrrrrrr}", r"\toprule",
         r" & \multicolumn{3}{c}{Uma \textit{thread}} & \multicolumn{3}{c}{Oito \textit{threads}} \\",
         r"\cmidrule(lr){2-4}\cmidrule(lr){5-7}",
         r"Operação & 3 disp. & 5 disp. & 10 disp. & 3 disp. & 5 disp. & 10 disp. \\", r"\midrule"]
    for name, fn in rows:
        o.append(f"{name} & " + " & ".join(num(fn(r, n), 1) for r in (mk1, mk)
                                           for n in ("3", "5", "10")) + r" \\")
    return o + [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]


def variant_table(d, label, caption, k=5):
    """Round time of the configuration variants for one model dimension."""
    import glob
    var = {}
    for key in ("d0", "fm0", "fm1s59", "fm0s50", "plain"):
        g = defaultdict(list)
        for path in sorted(glob.glob(f"{res}/x86-docker-{key}_net_*.csv")):
            with open(path) as f:
                for r in csv.DictReader(f):
                    g[(r["profile"], r["mode"], int(r["model_dim"]), int(r["num_clients"]))].append(r)
        var[key] = g
    fm = r"\texttt{FM}"
    configs = [("Padrão, $L=1$", 3, net), (r"Padrão, $L=0$$^{\ast}$", 2, var["d0"]),
               (fm + r", $L=1$, $\Delta=2^{59}$", 2, var["fm1s59"]),
               (fm + r", $L=0$, $\Delta=2^{40}$", 1, var["fm0"]),
               (fm + r", $L=0$, $\Delta=2^{50}$", 1, var["fm0s50"])]
    groups = [("Chave única", "single", configs + [("Em claro", None, var["plain"])]),
              ("Chave coletiva", "threshold", configs)]
    profs = [p for p in PROFILES if (p, "single", d, k) in net]
    out_lines = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4pt}",
                 r"\caption{\label{" + label + "}" + caption + "}",
                 r"\begin{tabular}{lrrr" + "r" * len(profs) + "}", r"\toprule",
                 r"Configuração & Comp. & Volume & Erro máx. & " +
                 " & ".join(PLABEL[p] if p != "none" else "Sem lim." for p in profs) + r" \\",
                 r"\midrule"]
    for mode_label, mode, cfgs in groups:
        out_lines.append(r"\multicolumn{" + str(4 + len(profs)) + r"}{l}{\textit{" + mode_label + r"}} \\")
        for name, comp, g in cfgs:
            m = "plain" if comp is None else mode
            if ("r20", m, d, k) not in g:
                continue
            v = sum(st.median(float(r[c]) for r in g[("r20", m, d, k)]) for c in
                    ("bytes_up", "bytes_aggregate_down", "bytes_partial_up", "bytes_model_down")) / k
            err = max(float(r["max_abs_err"]) for p in profs for r in g[(p, m, d, k)])
            if err == 0:
                e = "0"
            else:
                mant, x = f"{err:.1e}".split("e")
                e = "$" + mant.replace(".", "{,}") + r"\times10^{" + str(int(x)) + "}$"
            ts = []
            for p in profs:
                tt = st.median(float(r["total_ms"]) for r in g[(p, m, d, k)]) / 1e3
                ts.append("$<$0,001" if tt < 0.0005 else num(tt, 3) if tt < 1 else num(tt, 2))
            out_lines.append(f"{name} & {comp if comp else '---'} & {num(v / 1e6, 2)} & {e} & " +
                             " & ".join(ts) + r" \\")
        out_lines.append(r"\addlinespace")
    out_lines[-1] = r"\bottomrule"
    out_lines += [r"\end{tabular}", r"\end{table}", ""]
    return out_lines


def load_runs(pattern):
    import glob
    g = defaultdict(list)
    for path in sorted(glob.glob(f"{res}/{pattern}")):
        with open(path) as f:
            for r in csv.DictReader(f):
                g[(r["profile"], r["mode"], int(r["model_dim"]), int(r["num_clients"]))].append(r)
    return g


def times(g, key):
    return [float(r["total_ms"]) / 1e3 for r in g[key]]


def volume(g, key):
    return sum(st.median(float(r[c]) for r in g[key]) for c in
               ("bytes_up", "bytes_aggregate_down", "bytes_partial_up", "bytes_model_down")) / key[3]


def sec(x):
    return num(x, 3) if x < 1 else num(x, 2)


MODES = (("single", "Chave única", 4), ("threshold", "Chave coletiva", 6))


def slow_tables(d=7850, k=5):
    """Rounds with CPU-limited clients: appendix table and main-text table."""
    slow = load_runs("x86-docker-cpu005_net_*.csv")
    ap = [r"\begin{table}[htb!]", r"\centering", r"\small",
          r"\caption{\label{tab:ap-lentos}Rodadas de ponta a ponta com clientes limitados a 5\% de "
          r"um núcleo ($d = 7.850$, 5 clientes): mediana, mínimo e máximo das cinco rodadas, "
          r"parcela de rede, $(T - T_0)/T$, e "
          r"previsão da Equação~\eqref{eq:modelo-rede}. Tempos em segundos.}",
          r"\begin{tabular}{llrrrrrr}", r"\toprule",
          r"Modo & Perfil & Mediana & Mínimo & Máximo & Rede (\%) & Previsto & Erro (\%) \\",
          r"\midrule"]
    main = [r"\begin{table}[htb!]", r"\centering", r"\small",
            r"\caption{\label{tab:lentos}Tempo mediano de rodada, em segundos, com clientes sem "
            r"limite de CPU e com clientes limitados a 5\% de um núcleo, e parcela de rede, "
            r"$(T - T_0)/T$, com a cota ($d = 7.850$, 5 clientes).}",
            r"\begin{tabular}{lrrrrrr}", r"\toprule",
            r" & \multicolumn{3}{c}{Chave única} & \multicolumn{3}{c}{Chave coletiva} \\",
            r"\cmidrule(lr){2-4}\cmidrule(lr){5-7}",
            r"Perfil & Sem limite & 5\% & Rede (\%) & Sem limite & 5\% & Rede (\%) \\",
            r"\midrule"]
    cells = {p: [] for p in PROFILES}
    for mode, label, n_msg in MODES:
        t0 = st.median(times(slow, ("none", mode, d, k)))
        for i, p in enumerate(PROFILES):
            key = (p, mode, d, k)
            ts = times(slow, key)
            t = st.median(ts)
            if p == "none":
                frac, pred, err, share = "---", "---", "---", "---"
            else:
                rate, delay = PROFILES[p]
                pr = t0 + n_msg * delay / 1e3 + 8 * volume(slow, key) * (1 + ETA) / (rate * 1e6)
                frac, pred, err = num(100 * (1 - t0 / t), 1), num(pr, 3), num(100 * (pr - t) / t, 1)
                share = num(100 * (1 - t0 / t), 0)
            ap.append((label if i == 0 else "") + f" & {PLABEL[p]} & {num(t, 3)} & {num(min(ts), 3)} & "
                      f"{num(max(ts), 3)} & {frac} & {pred} & {err} \\\\")
            cells[p] += [sec(med(key, "total_ms") / 1e3), sec(t), share]
        ap.append(r"\addlinespace")
    ap[-1] = r"\bottomrule"
    ap += [r"\end{tabular}", r"\end{table}", ""]
    for p in PROFILES:
        main.append(f"{PLABEL[p]} & " + " & ".join(cells[p]) + r" \\")
    main += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]
    return ap, main


def loss_tables(d=7850, k=5):
    """Rounds with random packet loss: appendix table and main-text table."""
    runs = [("0", net), ("0,5", load_runs("x86-docker-loss05_net_*.csv")),
            ("1", load_runs("x86-docker-loss1_net_*.csv")),
            ("2", load_runs("x86-docker-loss2_net_*.csv"))]
    profs = ("r20", "r5")
    ap = [r"\begin{table}[htb!]", r"\centering", r"\small",
          r"\caption{\label{tab:ap-perda}Rodadas de ponta a ponta com perda aleatória de pacotes "
          r"($d = 7.850$, 5 clientes): mediana, mínimo e máximo das cinco rodadas, em segundos, e "
          r"razão entre a mediana e a da mesma configuração sem perda.}",
          r"\begin{tabular}{llrrrrr}", r"\toprule",
          r"Modo & Perfil & Perda (\%) & Mediana & Mínimo & Máximo & Razão \\", r"\midrule"]
    main = [r"\begin{table}[htb!]", r"\centering", r"\small",
            r"\caption{\label{tab:perda}Tempo mediano de rodada, em segundos, com perda aleatória "
            r"de pacotes em cada sentido ($d = 7.850$, 5 clientes). Entre parênteses, a razão em "
            r"relação à mesma configuração sem perda.}",
            r"\begin{tabular}{lrrrr}", r"\toprule",
            r" & \multicolumn{2}{c}{R20} & \multicolumn{2}{c}{R5} \\",
            r"\cmidrule(lr){2-3}\cmidrule(lr){4-5}",
            r"Perda (\%) & Chave única & Chave coletiva & Chave única & Chave coletiva \\",
            r"\midrule"]
    cells = {name: [] for name, _ in runs}
    for p in profs:
        for mode, label, _ in MODES:
            key = (p, mode, d, k)
            base = st.median(times(net, key))
            for name, g in runs:
                ts = times(g, key)
                t = st.median(ts)
                ap.append(f"{label} & {PLABEL[p]} & {name} & {num(t, 2)} & {num(min(ts), 2)} & "
                          f"{num(max(ts), 2)} & {num(t / base, 2)} \\\\")
                cells[name].append(num(t, 2) + ("" if name == "0" else f" ({num(t / base, 1)})"))
            ap.append(r"\addlinespace")
    ap[-1] = r"\bottomrule"
    ap += [r"\end{tabular}", r"\end{table}", ""]
    for name, _ in runs:
        main.append(f"{name} & " + " & ".join(cells[name]) + r" \\")
    main += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]
    return ap, main


def error_table():
    """Appendix detail of the error check: weighted aggregation and repeated decryption."""
    import glob
    with open(sorted(glob.glob(f"{res}/x86-docker_errcheck_*.csv"))[-1]) as f:
        rows = list(csv.DictReader(f))

    def sci(x):
        m, e = f"{x:.1e}".split("e")
        return "$" + m.replace(".", "{,}") + r"\times10^{" + str(int(e)) + "}$"

    def worst(tech, depth, scale, mode, agg, col="max_abs_err"):
        v = [float(r[col]) for r in rows if r["technique"] == tech and r["mult_depth"] == depth
             and r["scale_bits"] == scale and r["mode"] == mode and r["aggregation"] == agg]
        return sci(max(v)) if v else "---"

    o = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4.5pt}",
         r"\caption{\label{tab:ap-erro}Complemento da Tabela~\ref{tab:erro} ($N=2^{14}$, maior "
         r"valor entre 3, 5 e 10 clientes): erro absoluto máximo com ponderação homomórfica e "
         r"maior diferença entre duas decifragens do mesmo agregado por somas, nos dois modos de "
         r"chave.}",
         r"\begin{tabular}{lrrrrrr}", r"\toprule",
         r" & & & \multicolumn{2}{c}{Erro com ponderação} & \multicolumn{2}{c}{Redecifragem} \\",
         r"\cmidrule(lr){4-5}\cmidrule(lr){6-7}",
         r"Técnica & $L$ & $\log_2 \Delta$ & Única & Coletiva & Única & Coletiva \\", r"\midrule"]
    for tech, label in (("FLEXIBLEAUTOEXT", "Padrão"), ("FIXEDMANUAL", r"\texttt{FIXEDMANUAL}")):
        for scale in ("40", "50", "59"):
            for depth in ("1", "0"):
                if not any(r["technique"] == tech and r["scale_bits"] == scale
                           and r["mult_depth"] == depth for r in rows):
                    continue
                o.append(f"{label} & {depth} & {scale} & "
                         f"{worst(tech, depth, scale, 'single', 'weighted')} & "
                         f"{worst(tech, depth, scale, 'threshold', 'weighted')} & "
                         f"{worst(tech, depth, scale, 'single', 'sum', 'redecrypt_max_diff')} & "
                         f"{worst(tech, depth, scale, 'threshold', 'sum', 'redecrypt_max_diff')} \\\\")
        o.append(r"\addlinespace")
    o[-1] = r"\bottomrule"
    o += [r"\end{tabular}", r"\end{table}", ""]
    return o


def error_main_table():
    """Compact error table for the main text, with scale and integer headroom."""
    import glob
    with open(sorted(glob.glob(f"{res}/x86-docker_errcheck_*.csv"))[-1]) as f:
        rows = list(csv.DictReader(f))

    def sci(x):
        m, e = f"{x:.1e}".split("e")
        return "$" + m.replace(".", "{,}") + r"\times10^{" + str(int(e)) + "}$"

    def pick(tech, depth, scale, mode=None):
        return [r for r in rows if r["technique"] == tech and r["mult_depth"] == depth
                and r["scale_bits"] == scale and r["aggregation"] == "sum"
                and (mode is None or r["mode"] == mode)]

    def headroom(x):
        if x < 1:
            return num(x, 1)
        if x >= 1e6:
            return r"$\geq 10^{6}$"
        e = len(str(int(x))) - 1
        return str(int(x)) if x < 1000 else rf"$10^{{{e}}}$"

    o = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4.5pt}",
         r"\caption{\label{tab:erro}Agregação por somas em função da técnica de escala, da "
         r"profundidade $L$ e do parâmetro $\Delta$ ($N=2^{14}$): número de componentes, "
         r"logaritmo na base 2 do fator de escala reportado pela biblioteca, folga em bits "
         r"(logaritmo do módulo menos o do fator de escala), maior soma de "
         r"vetores constantes decifrada com erro relativo inferior a $10^{-3}$ no modo de chave "
         r"única, entre os valores 0,25, 0,4, 0,6, 1, 100, 500, $10^3$, $10^4$, $10^5$ e $10^6$, "
         r"e erro absoluto máximo com vetores aleatórios nos dois modos de chave (maior valor "
         r"entre 3, 5 e 10 clientes).}",
         r"\begin{tabular}{lrrrrrrrr}", r"\toprule",
         r" & & & & & & & \multicolumn{2}{c}{Erro absoluto máximo} \\", r"\cmidrule(lr){8-9}",
         r"Técnica & $L$ & $\log_2 \Delta$ & Comp. & Escala & Folga & Maior soma & Chave única & Chave coletiva \\",
         r"\midrule"]
    for tech, label in (("FLEXIBLEAUTOEXT", "Padrão"), ("FIXEDMANUAL", r"\texttt{FIXEDMANUAL}")):
        for scale in ("40", "50", "59"):
            for depth in ("1", "0"):
                sel = pick(tech, depth, scale)
                if not sel:
                    continue
                o.append(f"{label} & {depth} & {scale} & {sel[0]['num_limbs']} & "
                         f"{float(sel[0]['log2_scale']):.0f} & "
                         f"{round(float(sel[0]['log2_modulus']) - float(sel[0]['log2_scale'])):d} & "
                         f"{headroom(min(float(r['max_exact_sum']) for r in sel))} & "
                         f"{sci(max(float(r['max_abs_err']) for r in pick(tech, depth, scale, 'single')))} & "
                         f"{sci(max(float(r['max_abs_err']) for r in pick(tech, depth, scale, 'threshold')))} \\\\")
        o.append(r"\addlinespace")
    o[-1] = r"\bottomrule"
    return o + [r"\end{tabular}", r"\end{table}", ""]


def primitive_tables():
    """Primitive tables: one thread in the main text, eight threads in the appendix."""
    import glob

    def latest(path):
        with open(sorted(glob.glob(path))[-1]) as f:
            return list(csv.DictReader(f))
    m8 = read(micro_f)
    f8 = read(micro_f.replace("_micro_", "_microfixed_"))
    s8 = read(micro_f.replace("_micro_", "_seal_"))
    m1 = latest(f"{res}/singlethread/micro_*.csv")
    f1 = latest(f"{res}/singlethread/microfixed_*.csv")
    s1 = latest(f"{res}/singlethread/seal_*.csv")

    def val(rows, op, n, col="median_ms"):
        return float(next(r for r in rows if r["operation"] == op and r["mult_depth"] == "1"
                          and r["ring_dim"] == str(n))[col])
    dims = (8192, 16384, 32768, 65536)

    main_prim = [r"\begin{table}[htb!]", r"\centering", r"\small",
                 r"\caption{\label{tab:primitivas}Latência mediana das primitivas do CKKS (OpenFHE, "
                 r"técnica de escala padrão, profundidade~1, uma \textit{thread}), em "
                 r"milissegundos, na máquina de referência x86.}",
                 r"\begin{tabular}{lrrrr}", r"\toprule",
                 r"Operação & $N=2^{13}$ & $N=2^{14}$ & $N=2^{15}$ & $N=2^{16}$ \\", r"\midrule"]
    for op, label in OPS:
        main_prim.append(f"{label} & " + " & ".join(num(val(m1, op, n), 2) for n in dims) + r" \\")
    main_prim += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]

    ap = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4pt}",
          r"\caption{\label{tab:ap-uma-thread}Latência mediana das primitivas do CKKS na OpenFHE "
          r"(técnica de escala padrão, profundidade~1) com oito \textit{threads} e com uma, em "
          r"milissegundos.}",
          r"\begin{tabular}{lrrrrrrrr}", r"\toprule",
          r" & \multicolumn{4}{c}{Oito \textit{threads}} & \multicolumn{4}{c}{Uma \textit{thread}} \\",
          r"\cmidrule(lr){2-5}\cmidrule(lr){6-9}",
          r"Operação & $2^{13}$ & $2^{14}$ & $2^{15}$ & $2^{16}$ & $2^{13}$ & $2^{14}$ & $2^{15}$ & $2^{16}$ \\",
          r"\midrule"]
    for op, label in OPS:
        ap.append(f"{label} & " + " & ".join(num(val(m8, op, n), 2) for n in dims) + " & " +
                  " & ".join(num(val(m1, op, n), 2) for n in dims) + r" \\")
    ap += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]

    ap += [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4pt}",
           r"\caption{\label{tab:ap-primitivas}Dispersão das primitivas do CKKS na OpenFHE "
           r"($N=2^{14}$, profundidade~1, técnica de escala padrão) com uma e com oito "
           r"\textit{threads}: mediana, mínimo, máximo e desvio-padrão, em milissegundos.}",
           r"\begin{tabular}{lrrrrrrrr}", r"\toprule",
           r" & \multicolumn{4}{c}{Uma \textit{thread}} & \multicolumn{4}{c}{Oito \textit{threads}} \\",
           r"\cmidrule(lr){2-5}\cmidrule(lr){6-9}",
           r"Operação & Med. & Mín. & Máx. & Desvio & Med. & Mín. & Máx. & Desvio \\", r"\midrule"]
    for op, label in OPS:
        cells = []
        for rows in (m1, m8):
            cells += [num(val(rows, op, 16384, c), 2)
                      for c in ("median_ms", "min_ms", "max_ms", "stddev_ms")]
        ap.append(f"{label} & " + " & ".join(cells) + r" \\")
    ap += [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]

    sops = [("KeyGen", "Geração do par de chaves"), ("RelinKeyGen", "Geração da chave de relinearização"),
            ("Encrypt", "Cifragem"), ("Decrypt", "Decifragem (com decodificação)"),
            ("EvalMultScalarRescale", r"Mult.\ por escalar e \textit{rescale}")]

    def seal_table(openfhe, seal, label, caption, with_size):
        o = [r"\begin{table}[htb!]", r"\centering", r"\small", r"\setlength{\tabcolsep}{4.5pt}",
             r"\caption{\label{" + label + "}" + caption + "}",
             r"\begin{tabular}{lrrrrrr}", r"\toprule",
             r" & \multicolumn{2}{c}{$N=2^{13}$} & \multicolumn{2}{c}{$N=2^{14}$} & \multicolumn{2}{c}{$N=2^{15}$} \\",
             r"\cmidrule(lr){2-3}\cmidrule(lr){4-5}\cmidrule(lr){6-7}",
             r"Operação & OpenFHE & SEAL & OpenFHE & SEAL & OpenFHE & SEAL \\", r"\midrule"]
        for op, name in sops:
            cells = []
            for n in dims[:3]:
                cells += [num(val(openfhe, op, n), 2), num(val(seal, op, n), 2)]
            o.append(f"{name} & " + " & ".join(cells) + r" \\")
        if with_size:
            cells = []
            for n in dims[:3]:
                cells += [num(val(openfhe, "serialize_ciphertext", n, "artifact_bytes") / 1e3, 1),
                          num(val(seal, "serialize_ciphertext", n, "artifact_bytes") / 1e3, 1)]
            o.append("Tamanho do texto cifrado & " + " & ".join(cells) + r" \\")
        return o + [r"\bottomrule", r"\end{tabular}", r"\end{table}", ""]

    main_seal = seal_table(
        f1, s1, "tab:seal",
        r"Primitivas do CKKS na OpenFHE (técnica \texttt{FIXEDMANUAL}) e na SEAL, ambas com uma "
        r"\textit{thread} (profundidade~1, 128~bits, máquina de referência x86). Latência mediana "
        r"em milissegundos e tamanho do texto cifrado em kB.", True)
    ap += seal_table(
        f8, s8, "tab:ap-seal-oito-threads",
        r"Primitivas do CKKS na OpenFHE (técnica \texttt{FIXEDMANUAL}) com oito \textit{threads} e "
        r"na SEAL com uma (profundidade~1). Latência mediana em milissegundos.", False)
    return ap, main_prim, main_seal


lines += [""] + variant_table(
    100000, "tab:ap-variantes",
    r"Rodada de ponta a ponta nas variantes de configuração para $d = 10^5$, com 5 clientes: "
    r"volume por cliente nos dois sentidos, em MB, erro absoluto máximo e tempo mediano por "
    r"perfil, em segundos."
        r" Comp. é o número de componentes do texto cifrado, e \texttt{FM} indica a técnica \texttt{FIXEDMANUAL}. O asterisco marca a configuração sem folga para a parte inteira dos valores (Seção~\ref{sec:res-erro}).")
for clients in (3, 10):
    lines += variant_table(
        7850, f"tab:ap-variantes-k{clients}",
        rf"Rodada de ponta a ponta nas variantes de configuração para $d = 7.850$, com {clients} "
        r"clientes: volume por cliente nos dois sentidos, em MB, erro absoluto máximo e tempo "
        r"mediano por perfil, em segundos."
        r" Comp. é o número de componentes do texto cifrado, e \texttt{FM} indica a técnica \texttt{FIXEDMANUAL}. O asterisco marca a configuração sem folga para a parte inteira dos valores (Seção~\ref{sec:res-erro}).", k=clients)
slow_ap, slow_main = slow_tables()
loss_ap, loss_main = loss_tables()
lines += slow_ap + loss_ap + error_table()
prim_ap, prim_main, seal_main = primitive_tables()
lines += prim_ap

if len(sys.argv) > 6:
    with open(sys.argv[6], "w") as f:
        f.write("\n".join(variant_table(
            7850, "tab:variantes",
            r"Rodada de ponta a ponta nas variantes de configuração para $d = 7.850$, com 5 "
            r"clientes: volume por cliente nos dois sentidos, em MB, erro absoluto máximo e tempo "
            r"mediano por perfil, em segundos."
        r" Comp. é o número de componentes do texto cifrado, e \texttt{FM} indica a técnica \texttt{FIXEDMANUAL}. O asterisco marca a configuração sem folga para a parte inteira dos valores (Seção~\ref{sec:res-erro}).")) + "\n\n" + "\n".join(slow_main) + "\n" +
                "\n".join(loss_main) + "\n" + "\n".join(prim_main) + "\n" +
                "\n".join(seal_main) + "\n" + "\n".join(mk_main_table()) + "\n" +
                "\n".join(error_main_table()) + "\n")

with open(out, "w") as f:
    f.write("\n".join(lines) + "\n")
