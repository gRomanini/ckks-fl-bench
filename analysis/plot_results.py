#!/usr/bin/env python3
"""Generate plots and a summary report from benchmark CSVs.

Usage: python3 analysis/plot_results.py [results_dir] [target]

Files are named <target>_<kind>_<timestamp>.csv (see scripts/run_bench.sh). For
each kind, the latest run of the selected target is used, so runs are never
mixed. The target is the second argument, or PLOT_TARGET, or else the target of
the most recent micro run.

Writes PNGs and summary.md to <results_dir>/plots/.
"""
import glob
import math
import os
import re
import sys

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import pandas as pd
from matplotlib.lines import Line2D
from matplotlib.ticker import FixedLocator, FuncFormatter, LogLocator, NullFormatter, NullLocator

# Figures are drawn close to their printed width (0.72 and 1.0 of a 16 cm text block), so
# the text keeps a readable size, in a Helvetica-like face that matches the document.
SINGLE = (5.6, 3.5)
DOUBLE = (8.4, 3.4)
plt.rcParams.update({
    "font.family": ["Nimbus Sans", "Liberation Sans", "DejaVu Sans"],
    "mathtext.fontset": "custom",
    "mathtext.rm": "Nimbus Sans",
    "mathtext.it": "Nimbus Sans:italic",
    "mathtext.bf": "Nimbus Sans:bold",
    "font.size": 10,
    "axes.labelsize": 10,
    "axes.titlesize": 10,
    "legend.fontsize": 9,
    "lines.linewidth": 1.6,
    "lines.markersize": 5,
})

RESULTS_DIR = sys.argv[1] if len(sys.argv) > 1 else "results"
PLOTS_DIR = os.path.join(RESULTS_DIR, "plots")
os.makedirs(PLOTS_DIR, exist_ok=True)

# Statistic plotted and tabulated: median by default (robust to outliers from
# multithreading and background load); PLOT_STAT=mean_ms switches to the mean.
STAT = os.environ.get("PLOT_STAT", "median_ms")
STAT_NAME = {"median_ms": "mediana", "mean_ms": "média"}.get(STAT, STAT)

OP_LABEL = {
    "KeyGen": "geração de chaves", "Encrypt": "cifragem", "Decrypt": "decifragem",
    "EvalAdd": "adição", "EvalMultScalar": "mult. por escalar",
    "EvalMult": "mult. ct×ct",
    "EvalMultScalarRescale": "mult. por escalar com rescale",
}
PHASE_LABEL = {
    "encrypt_model": "cifragem (um cliente)",
    "aggregate_round": "agregação ponderada",
    "aggregate_round_unweighted": "agregação só com somas",
    "decrypt_round": "decifragem",
}
MODE_LABEL = {"single": "chave única", "threshold": "chave coletiva"}
PROFILE_LABEL = {"none": "sem limite", "r100": "R100", "r20": "R20", "r5": "R5", "r1": "R1"}

KINDS = ("micro", "microfixed", "model", "mk", "paillier", "seal", "net", "sysmon", "phases")
FNAME = re.compile(r"^(?P<target>.+)_(?P<kind>[a-z]+)_(?P<ts>\d{8}(?:-\d{6})?)\.(?:csv|txt)$")


def runs(kind):
    """All (target, timestamp, path) for one kind of result file."""
    out = []
    for f in glob.glob(os.path.join(RESULTS_DIR, f"*_{kind}_*.csv")):
        m = FNAME.match(os.path.basename(f))
        if m and m["kind"] == kind:
            out.append((m["target"], m["ts"], f))
    return out


def pick_target():
    if len(sys.argv) > 2:
        return sys.argv[2]
    if os.environ.get("PLOT_TARGET"):
        return os.environ["PLOT_TARGET"]
    micro = [r for r in runs("micro") if not r[0].endswith("-quick")]
    if not micro:
        micro = runs("micro")
    return max(micro, key=lambda r: r[1])[0] if micro else None


def load(kind, target, fallback=True):
    """Latest run of `kind` for `target` (or, failing that, of any target)."""
    rs = runs(kind)
    mine = [r for r in rs if r[0] == target]
    if not mine and fallback and rs:
        mine = [max(rs, key=lambda r: r[1])]
        print(f"{kind}: no run for '{target}', using {os.path.basename(mine[0][2])}")
    if not mine:
        return None
    _, ts, path = max(mine, key=lambda r: r[1])
    df = pd.read_csv(path)
    df.attrs["source"] = os.path.basename(path)
    df.attrs["ts"] = ts
    return df


def load_single_thread(kind):
    """Latest single-thread microbenchmark of `kind` (results/singlethread/)."""
    files = sorted(glob.glob(os.path.join(RESULTS_DIR, "singlethread", f"{kind}_*.csv")))
    if not files:
        return None
    df = pd.read_csv(files[-1])
    df.attrs["source"] = os.path.basename(files[-1])
    return df


def br(x, _pos=None):
    """Number in Brazilian notation: dot for thousands, comma for decimals."""
    if abs(x) >= 1000:
        return f"{x:,.0f}".replace(",", ".")
    return f"{x:g}".replace(".", ",")


def log_axis(ax, lo, hi, axis="y", bars=False):
    """Log axis whose grid lines all carry a label.

    lo and hi are the extremes of the plotted data. Ranges under three decades get plain
    numbers in 1-2-5 steps (1-2-3-5 when narrower than a decade), since powers of ten
    would leave two or three labels. Wider ranges get one label per decade, written as a
    power of ten, with unlabelled minor tick marks and no minor grid.
    """
    span = math.log10(hi / lo)
    a = ax.yaxis if axis == "y" else ax.xaxis
    set_lim = ax.set_ylim if axis == "y" else ax.set_xlim
    a.set_minor_formatter(NullFormatter())
    if span >= 3.0:
        pad = 10 ** (0.05 * span)
        low = 10.0 ** math.floor(math.log10(lo)) if bars else lo / pad
        decades = [10.0 ** e for e in range(math.floor(math.log10(lo)), math.ceil(math.log10(hi)) + 1)]
        a.set_major_locator(FixedLocator([v for v in decades if low <= v <= hi * pad]))
        a.set_major_formatter(FuncFormatter(lambda v, _pos: rf"$10^{{{round(math.log10(v))}}}$"))
        a.set_minor_locator(LogLocator(base=10, subs=range(2, 10)))
        set_lim(low, hi * pad)
        return
    steps = (1, 2, 3, 5) if span < 1.2 else (1, 2, 5)
    cand = sorted(m * 10.0 ** e
                  for e in range(math.floor(math.log10(lo)) - 1, math.ceil(math.log10(hi)) + 2)
                  for m in steps)
    first = max(v for v in cand if v <= lo * 1.06)
    last = min(v for v in cand if v >= hi / 1.06)
    pad = (last / first) ** 0.03
    a.set_major_locator(FixedLocator([v for v in cand if first <= v <= last]))
    a.set_major_formatter(FuncFormatter(br))
    a.set_minor_locator(NullLocator())
    set_lim(min(first, lo) / pad, max(last, hi) * pad)


def line_range(ax):
    """Smallest and largest positive y value among the lines of an axes."""
    ys = [y for line in ax.lines for y in line.get_ydata() if y > 0]
    return min(ys), max(ys)


def tidy(ax, log_y=False, y_grid_only=False):
    """Grid behind the marks and only on labelled ticks; Brazilian number format."""
    ax.set_axisbelow(True)
    if ax.get_xscale() != "log" or ax.xaxis.get_transform().base != 10:
        ax.xaxis.set_minor_locator(NullLocator())
    if log_y:
        log_axis(ax, *line_range(ax))
    elif ax.get_yscale() == "linear":
        ax.yaxis.set_major_formatter(FuncFormatter(br))
        if ax.lines and ax.get_ylim()[0] > 0:
            ax.set_ylim(bottom=0)
    ax.grid(False, which="minor")
    ax.grid(True, which="major", axis="y" if y_grid_only else "both", alpha=0.3)


def legend_below(ax, ncol, y=-0.2, fontsize=None):
    """Frameless legend under the axes, so it never covers the data."""
    ax.legend(loc="upper center", bbox_to_anchor=(0.5, y), ncol=ncol, frameon=False,
              columnspacing=1.2, handlelength=2.0, fontsize=fontsize)


def save(fig, name, bottom=None):
    # Single-panel figures carry no title: the caption in the text already has it.
    if len(fig.axes) == 1:
        fig.axes[0].set_title("")
    fig.tight_layout()
    if bottom is not None:
        fig.subplots_adjust(bottom=bottom)
    fig.savefig(os.path.join(PLOTS_DIR, name), dpi=200)
    plt.close(fig)


def ops_of(df, ops, depth=1):
    return df[(df.mult_depth == depth) & df.operation.isin(ops)]


def plot_latency_vs_n(micro, threads=""):
    ops = ["KeyGen", "Encrypt", "Decrypt", "EvalAdd", "EvalMultScalar", "EvalMult"]
    d1 = ops_of(micro, ops)
    if d1.empty:
        return
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.5))
    for op in ops:
        s = d1[d1.operation == op].sort_values("ring_dim")
        if not s.empty:
            ax.plot(s.ring_dim, s[STAT], marker="o", label=OP_LABEL[op])
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xlabel("dimensão do anel N")
    ax.set_ylabel(f"latência ({STAT_NAME}, ms)")
    ax.set_title(f"Latência das primitivas do CKKS (profundidade 1{threads})")
    legend_below(ax, 3)
    tidy(ax, log_y=True)
    save(fig, "latency_vs_n.png")


def plot_cpu_vs_n(micro):
    ops = ["KeyGen", "Encrypt", "Decrypt"]
    d1 = ops_of(micro, ops)
    if d1.empty or "cpu_user_ms" not in d1.columns:
        return
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.5))
    colors = {"KeyGen": "tab:blue", "Encrypt": "tab:orange", "Decrypt": "tab:green"}
    for op in ops:
        s = d1[d1.operation == op].sort_values("ring_dim")
        if not s.empty:
            ax.plot(s.ring_dim, s.cpu_user_ms, marker="o", color=colors[op],
                    label=f"{OP_LABEL[op]} (CPU)")
            ax.plot(s.ring_dim, s[STAT], marker="x", linestyle="--", color=colors[op],
                    label=f"{OP_LABEL[op]} (relógio)")
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xlabel("dimensão do anel N")
    ax.set_ylabel("tempo (ms)")
    ax.set_title("Tempo de CPU e tempo de relógio (profundidade 1)")
    legend_below(ax, 3, fontsize=8.5)
    tidy(ax, log_y=True)
    save(fig, "cpu_vs_n.png")


def plot_throughput_vs_n(micro):
    enc = micro[(micro.mult_depth == 1) & (micro.operation == "Encrypt")]
    if enc.empty:
        return
    enc = enc.sort_values("ring_dim").copy()
    enc["values_per_s"] = enc.batch_slots * 1000.0 / enc.median_ms
    fig, ax = plt.subplots(figsize=SINGLE)
    ax.plot(enc.ring_dim, enc.values_per_s, marker="s", color="tab:green")
    ax.set_xscale("log", base=2)
    ax.set_xlabel("dimensão do anel N")
    ax.set_ylabel("vazão de cifragem (valores/s)")
    ax.set_title("Vazão de cifragem do CKKS (profundidade 1)")
    tidy(ax)
    save(fig, "throughput_vs_n.png")


def plot_size_vs_n(micro):
    sz = micro[micro.operation == "serialize_ciphertext"].sort_values("ring_dim")
    if sz.empty:
        return
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.25))
    for depth in sorted(sz.mult_depth.unique()):
        s = sz[sz.mult_depth == depth]
        ax.plot(s.ring_dim, s.artifact_bytes / 1e3, marker="s",
                label=f"profundidade {depth}")
    ax.set_xscale("log", base=2)
    ax.set_xlabel("dimensão do anel N")
    ax.set_ylabel("tamanho do texto cifrado (kB)")
    ax.set_title("Tamanho do texto cifrado CKKS")
    legend_below(ax, 3)
    tidy(ax)
    save(fig, "ciphertext_size_vs_n.png")


def plot_model_cost(model):
    base = model[model.num_clients == 5]
    if base.empty:
        return
    # Same colours as the primitives they are built from in the latency figure.
    phases = [("encrypt_model", "-", "tab:orange"), ("aggregate_round", "-", "tab:purple"),
              ("aggregate_round_unweighted", ":", "tab:red"), ("decrypt_round", "-", "tab:green")]
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.5))
    for ph, ls, color in phases:
        s = base[base.phase == ph].sort_values("model_dim")
        if not s.empty:
            ax.plot(s.model_dim, s[STAT], marker="o", linestyle=ls, color=color,
                    label=PHASE_LABEL[ph])
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("dimensão do modelo d")
    ax.set_ylabel("tempo (ms)")
    ax.set_title("Custo por fase da rodada (5 clientes)")
    legend_below(ax, 2)
    tidy(ax, log_y=True)
    save(fig, "model_cost.png")


def plot_model_comm(model):
    s = model[(model.num_clients == 5) & (model.phase == "encrypt_model")]
    s = s.sort_values("model_dim")
    if s.empty:
        return
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.25))
    ax.plot(s.model_dim, s.bytes_per_client / 1e6, marker="o",
            label="por cliente")
    ax.plot(s.model_dim, s.bytes_total_round / 1e6, marker="^",
            label="total por rodada")
    ax.set_xscale("log")
    ax.set_yscale("log")
    ax.set_xlabel("dimensão do modelo d")
    ax.set_ylabel("comunicação (MB)")
    ax.set_title("Comunicação por rodada (5 clientes)")
    legend_below(ax, 2)
    tidy(ax, log_y=True)
    save(fig, "model_comm.png")


def mk_latency(mk):
    """Collaborative-decryption latency with parallel partials: one partial + fusion."""
    piv = mk.pivot_table(index="num_devices", columns="operation", values=STAT)
    if {"partial_decrypt_main", "fusion"} <= set(piv.columns):
        return piv["partial_decrypt_main"] + piv["fusion"]
    return None


def plot_mk_vs_devices(mk, threads=""):
    ops = [("joint_keygen", "geração da chave coletiva"),
           ("collaborative_decrypt_total", "decifragem colaborativa (trabalho total)"),
           ("partial_decrypt_main", "decifragem parcial (por dispositivo)"),
           ("fusion", "fusão"),
           ("aggregate", "agregação")]
    if mk.empty:
        return
    fig, ax = plt.subplots(figsize=(SINGLE[0], SINGLE[1] + 0.6))
    for op, label in ops:
        s = mk[mk.operation == op].sort_values("num_devices")
        if not s.empty:
            ax.plot(s.num_devices, s[STAT], marker="o", label=label)
    lat = mk_latency(mk)
    if lat is not None:
        ax.plot(lat.index, lat.values, marker="s", linestyle="--", color="black",
                label="decifragem colaborativa (latência)")
    ax.set_xlabel("número de dispositivos")
    ax.set_ylabel(f"tempo ({STAT_NAME}, ms)")
    ax.set_title(f"Custo do modo de chave coletiva (N = 16384{threads})")
    legend_below(ax, 2, fontsize=8.5)
    ax.set_xticks(sorted(mk.num_devices.unique()))
    tidy(ax)
    save(fig, "mk_vs_devices.png")


def _round_total(df):
    """Total round time (encrypt+aggregate+decrypt) and comm per model_dim."""
    phases = ["encrypt_model", "aggregate_round", "decrypt_round"]
    sub = df[df.phase.isin(phases)]
    t = sub.groupby("model_dim")[STAT].sum()
    comm = df.groupby("model_dim").bytes_total_round.first()
    return t, comm


def plot_paillier_compare(model, paillier):
    if model is None or paillier is None:
        return
    ckks = model[model.num_clients == 5]
    pail = paillier[paillier.num_clients == 5]
    t_ckks, c_ckks = _round_total(ckks)
    t_pail, c_pail = _round_total(pail)
    dims = sorted(set(t_ckks.index) & set(t_pail.index))
    if not dims:
        return
    import numpy as np
    x = np.arange(len(dims))
    w = 0.38
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(DOUBLE[0], DOUBLE[1] + 0.2))

    def value_labels(ax, values, fmt, log):
        # Four bars per panel: each one carries its value, read off the log axis otherwise.
        for xi, v in zip(list(x - w / 2) + list(x + w / 2), values):
            ax.text(xi, v * 1.12 if log else v + 0.012 * max(values) * 1.15, fmt(v),
                    ha="center", va="bottom", fontsize=8.5)

    def ms(v):
        return (f"{v:.1f} ms" if v < 1000 else f"{v / 1000:.1f} s").replace(".", ",")

    ax1.bar(x - w / 2, [t_ckks[d] for d in dims], w, label="CKKS", color="tab:blue")
    ax1.bar(x + w / 2, [t_pail[d] for d in dims], w, label="Paillier",
            color="tab:red")
    ax1.set_yscale("log")
    ax1.set_xticks(x)
    ax1.set_xticklabels([f"d = {br(d)}" for d in dims])
    ax1.set_ylabel("tempo de rodada (ms)")
    ax1.set_title("Tempo de rodada (5 clientes)")
    times = [t_ckks[d] for d in dims] + [t_pail[d] for d in dims]
    log_axis(ax1, min(times), max(times) * 1.6, bars=True)
    tidy(ax1, y_grid_only=True)
    value_labels(ax1, times, ms, log=True)
    ax2.bar(x - w / 2, [c_ckks[d] / 1e6 for d in dims], w, label="CKKS",
            color="tab:blue")
    ax2.bar(x + w / 2, [c_pail[d] / 1e6 for d in dims], w, label="Paillier",
            color="tab:red")
    ax2.set_xticks(x)
    ax2.set_xticklabels([f"d = {br(d)}" for d in dims])
    ax2.set_ylabel("comunicação por rodada (MB)")
    ax2.set_title("Comunicação por rodada (5 clientes)")
    volumes = [c_ckks[d] / 1e6 for d in dims] + [c_pail[d] / 1e6 for d in dims]
    ax2.set_ylim(0, max(volumes) * 1.15)
    tidy(ax2, y_grid_only=True)
    value_labels(ax2, volumes, lambda v: f"{v:.1f} MB".replace(".", ","), log=False)
    handles, labels = ax1.get_legend_handles_labels()
    fig.legend(handles, labels, loc="lower center", ncol=2, frameon=False)
    save(fig, "paillier_vs_ckks.png", bottom=0.2)


def plot_openfhe_vs_seal(openfhe, seal, label, threads=""):
    if openfhe is None or seal is None:
        return
    ops = ["KeyGen", "Encrypt", "Decrypt", "EvalMultScalarRescale"]
    of = ops_of(openfhe, ops)
    sl = ops_of(seal, ops)
    if of.empty or sl.empty:
        return
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(DOUBLE[0], DOUBLE[1] + 0.45))
    colors = {"KeyGen": "tab:blue", "Encrypt": "tab:orange",
              "Decrypt": "tab:green", "EvalMultScalarRescale": "tab:purple"}
    for op in ops:
        a = of[of.operation == op].sort_values("ring_dim")
        b = sl[sl.operation == op].sort_values("ring_dim")
        if not a.empty:
            ax1.plot(a.ring_dim, a[STAT], marker="o", color=colors[op])
        if not b.empty:
            ax1.plot(b.ring_dim, b[STAT], marker="x", linestyle="--", color=colors[op])
    ax1.set_xscale("log", base=2)
    ax1.set_yscale("log")
    ax1.set_xlabel("dimensão do anel N")
    ax1.set_ylabel(f"latência ({STAT_NAME}, ms)")
    ax1.set_title(f"Latência das primitivas (profundidade 1{threads})")
    tidy(ax1, log_y=True)

    of_sz = openfhe[(openfhe.mult_depth == 1) &
                    (openfhe.operation == "serialize_ciphertext")].sort_values("ring_dim")
    sl_sz = seal[(seal.mult_depth == 1) &
                 (seal.operation == "serialize_ciphertext")].sort_values("ring_dim")
    neutral = "0.25"
    ax2.plot(of_sz.ring_dim, of_sz.artifact_bytes / 1e3, marker="o", color=neutral)
    ax2.plot(sl_sz.ring_dim, sl_sz.artifact_bytes / 1e3, marker="x",
             linestyle="--", color=neutral)
    ax2.set_xscale("log", base=2)
    ax2.set_xlabel("dimensão do anel N")
    ax2.set_ylabel("tamanho do texto cifrado (kB)")
    ax2.set_title("Tamanho do texto cifrado (profundidade 1)")
    tidy(ax2)
    # One legend for both panels: colour is the operation, line style is the library.
    handles = [Line2D([], [], color=colors[op], marker="o") for op in ops]
    handles += [Line2D([], [], color=neutral, marker="o"),
                Line2D([], [], color=neutral, marker="x", linestyle="--")]
    fig.legend(handles, [OP_LABEL[op] for op in ops] + [label, "SEAL"], loc="lower center",
               ncol=3, frameon=False, columnspacing=1.4, handlelength=2.2)
    save(fig, "openfhe_vs_seal.png", bottom=0.3)


def sysmon_summary(target):
    """Mean/max temperature and CPU utilization per benchmark phase."""
    sm, ph = load("sysmon", target, fallback=False), load("phases", target, fallback=False)
    if sm is None or ph is None or sm.attrs["ts"] != ph.attrs["ts"]:
        return None
    rows = []
    for _, p in ph.iterrows():
        w = sm[(sm.epoch >= p.start_epoch) & (sm.epoch <= p.end_epoch)]
        rows.append({"phase": p.phase, "seconds": round(p.end_epoch - p.start_epoch, 1),
                     "cpu_util_mean": w.cpu_util_pct.mean(),
                     "temp_mean": w.temp_c.mean(), "temp_max": w.temp_c.max(),
                     "freq_mean": w.freq_mhz.mean()})
    return pd.DataFrame(rows)


def net_medians(net):
    cols = ["total_ms", "upload_ms", "server_deserialize_ms", "aggregate_ms",
            "decrypt_phase_ms", "fusion_ms", "broadcast_ms", "client_encrypt_ms",
            "client_decrypt_ms", "bytes_up", "bytes_aggregate_down", "bytes_partial_up"]
    return net.groupby(["profile", "mode", "model_dim", "num_clients"], sort=False)[cols] \
              .median().reset_index()


def plot_net_rounds(net):
    """Share of the end-to-end round time added by the network, per profile.

    The time of the same configuration without shaping (T0) is taken as the
    computation and protocol share; the remainder (T - T0) is the network share.
    """
    import numpy as np
    med = net_medians(net)
    dims = sorted(med.model_dim.unique())
    fig, axes = plt.subplots(1, len(dims), figsize=(DOUBLE[0], DOUBLE[1] + 0.5), squeeze=False)
    for ax, d in zip(axes[0], dims):
        sub = med[(med.model_dim == d) & (med.num_clients == 5)]
        profiles = [p for p in dict.fromkeys(sub.profile) if p != "none"]
        x = np.arange(len(profiles))
        w = 0.38
        for k, (mode, color) in enumerate((("single", "tab:blue"), ("threshold", "tab:orange"))):
            m = sub[sub["mode"] == mode].set_index("profile")
            t0 = m.loc["none", "total_ms"]
            comp = np.array([100.0 * t0 / m.loc[p, "total_ms"] for p in profiles])
            pos = x + (k - 0.5) * w
            ax.bar(pos, 100.0 - comp, w, color=color,
                   label=f"{MODE_LABEL[mode]}: acréscimo devido à rede")
            ax.bar(pos, comp, w, bottom=100.0 - comp, color=color, alpha=0.4,
                   label=f"{MODE_LABEL[mode]}: tempo sem limitação de rede")
            for xi, c in zip(pos, comp):
                ax.text(xi, 100.0 - c - 3, f"{100.0 - c:.0f}%", ha="center", va="top",
                        fontsize=8, color="white")
        ax.set_ylim(0, 100)
        ax.set_xticks(x)
        ax.set_xticklabels([PROFILE_LABEL.get(p, p) for p in profiles])
        ax.set_xlabel("perfil de rede")
        ax.set_ylabel("parcela do tempo de rodada (%)")
        ax.set_title(f"d = {br(d)}, 5 clientes")
        tidy(ax, y_grid_only=True)
    handles, labels = axes[0][0].get_legend_handles_labels()
    fig.legend(handles, labels, loc="lower center", ncol=2, frameon=False)
    save(fig, "net_round_time.png", bottom=0.3)


def md(df, **kw):
    return df.to_markdown(**kw)


def write_report(target, micro, microfixed, model, mk, paillier, seal, net=None):
    lines = [f"# Benchmark summary — target `{target}`\n"]
    srcs = [d.attrs["source"] for d in (micro, microfixed, model, mk, paillier, seal)
            if d is not None]
    lines.append("Sources: " + ", ".join(f"`{s}`" for s in srcs) + "\n")
    lines.append("Sizes in kB/MB are decimal (10^3 / 10^6 bytes).\n")

    prim_ops = ["KeyGen", "RelinKeyGen", "Encode", "Encrypt", "Decrypt", "EvalAdd",
                "EvalMultScalar", "EvalMultScalarRescale", "EvalMult"]
    for name, df in (("OpenFHE default scaling", micro),
                     ("OpenFHE FIXEDMANUAL", microfixed)):
        if df is None:
            continue
        lines.append(f"## Primitives, {name} (depth=1), {STAT}\n")
        piv = ops_of(df, prim_ops).pivot_table(index="operation", columns="ring_dim",
                                               values=STAT)
        lines.append(md(piv.round(3)))
        lines.append("")
        sz = df[df.operation.isin(["serialize_ciphertext", "num_limbs"])]
        if not sz.empty:
            lines.append(f"## Ciphertext size (kB) and RNS limbs, {name}\n")
            piv = sz.pivot_table(index=["ring_dim", "mult_depth"], columns="operation",
                                 values="artifact_bytes")
            if "serialize_ciphertext" in piv:
                piv["serialize_ciphertext"] = (piv["serialize_ciphertext"] / 1e3).round(1)
            lines.append(md(piv))
            lines.append("")

    if model is not None:
        lines.append(f"## FL rounds, {STAT} (current_rss_kb on aggregate_round ≈ aggregator memory)\n")
        cols = ["model_dim", "num_clients", "num_ciphertexts", "phase", "mean_ms",
                "median_ms", "stddev_ms", "repeats", "peak_rss_kb", "current_rss_kb",
                "bytes_total_round", "max_abs_err", "mean_abs_err"]
        cols = [c for c in cols if c in model.columns]
        lines.append(md(model[cols], index=False))
        lines.append("")

    if mk is not None:
        lines.append(f"## Collective-key multiparty (N=16384), {STAT}\n")
        piv = mk.pivot_table(index="operation", columns="num_devices", values=STAT)
        lines.append(md(piv.round(3)))
        lat = mk_latency(mk)
        if lat is not None:
            lines.append("\nCollaborative-decryption latency (one partial + fusion), ms: "
                         + ", ".join(f"{int(k)} devices = {v:.2f}" for k, v in lat.items()))
        sizes = mk[mk.operation.isin(["size_partial_share", "comm_collab_decrypt",
                                      "size_joint_pubkey"])]
        if not sizes.empty:
            lines.append("\nSizes (bytes):\n")
            lines.append(md(sizes.pivot_table(index="operation", columns="num_devices",
                                              values="artifact_bytes")))
        lines.append("")

    if paillier is not None:
        lines.append("## Paillier baseline (3072-bit, ~128-bit security)\n")
        prim = paillier[paillier.phase.str.startswith("primitive_") |
                        (paillier.phase == "keygen")]
        if not prim.empty:
            lines.append("Per-primitive cost (one parameter):\n")
            lines.append(md(prim[["phase", "mean_ms", "median_ms", "repeats", "bytes_per_client"]]
                            .round(4), index=False))
            lines.append("")
        rnd = paillier[paillier.num_clients == 5]
        if not rnd.empty:
            lines.append("Round cost (5 clients):\n")
            lines.append(md(rnd[["model_dim", "phase", "mean_ms", "median_ms", "bytes_total_round",
                                 "max_abs_err", "mean_abs_err"]], index=False))
            lines.append("")

    if seal is not None:
        ref, label = (microfixed, "OpenFHE FIXEDMANUAL") if microfixed is not None \
            else (micro, "OpenFHE default")
        if ref is not None:
            lines.append(f"## {label} vs SEAL (depth=1)\n")
            ops = ["KeyGen", "RelinKeyGen", "Encrypt", "Decrypt", "DecryptOnly",
                   "EvalAdd", "EvalMultScalar", "EvalMultScalarRescale", "EvalMult",
                   "serialize_ciphertext", "num_limbs"]
            of = ops_of(ref, ops).copy()
            sl = ops_of(seal, ops).copy()
            of["lib"] = label
            sl["lib"] = "SEAL"
            both = pd.concat([of, sl], ignore_index=True)
            both["value"] = both.apply(
                lambda r: r.artifact_bytes / 1e3 if r.operation == "serialize_ciphertext"
                else (r.artifact_bytes if r.operation == "num_limbs" else r[STAT]), axis=1)
            piv = both.pivot_table(index=["operation", "lib"], columns="ring_dim",
                                   values="value")
            lines.append("Latency in ms; serialize_ciphertext in kB; num_limbs is a count. "
                         "Decrypt includes decoding in both libraries.\n")
            lines.append(md(piv.round(3)))
            lines.append("")

    if net is not None:
        lines.append(f"## End-to-end rounds over emulated networks (median of {int(net['round'].max())} rounds)\n")
        lines.append(f"Source: `{net.attrs['source']}`. Times in ms; sizes in bytes.\n")
        lines.append(md(net_medians(net).round(2), index=False))
        lines.append("")

    sm = sysmon_summary(target)
    if sm is not None:
        lines.append("## System metrics per phase (sysmon)\n")
        lines.append(md(sm.round(1), index=False))
        lines.append("")

    with open(os.path.join(PLOTS_DIR, "summary.md"), "w") as f:
        f.write("\n".join(lines))


def main():
    target = pick_target()
    if target is None:
        print("no micro results found")
        return
    print(f"target: {target}")
    micro = load("micro", target)
    microfixed = load("microfixed", target, fallback=False)
    model = load("model", target)
    mk = load("mk", target)
    paillier = load("paillier", target)
    seal = load("seal", target)
    net = load("net", target)
    if net is not None:
        plot_net_rounds(net)

    # Primitive latencies are plotted from the single-thread runs when present;
    # the CPU-versus-wall plot keeps the default-thread run, which shows the parallelism.
    micro1 = load_single_thread("micro")
    fixed1, seal1 = load_single_thread("microfixed"), load_single_thread("seal")
    one = ", uma thread"
    if micro1 is not None:
        plot_latency_vs_n(micro1, one)
    elif micro is not None:
        plot_latency_vs_n(micro)
    if micro is not None:
        plot_cpu_vs_n(micro)
        plot_throughput_vs_n(micro)
        plot_size_vs_n(micro)
    if model is not None:
        plot_model_cost(model)
        plot_model_comm(model)
    mk1 = load_single_thread("mk")
    if mk1 is not None:
        plot_mk_vs_devices(mk1, one)
    elif mk is not None:
        plot_mk_vs_devices(mk)
    plot_paillier_compare(model, paillier)
    if fixed1 is not None and seal1 is not None:
        plot_openfhe_vs_seal(fixed1, seal1, "OpenFHE", one)
    elif microfixed is not None:
        plot_openfhe_vs_seal(microfixed, seal, "OpenFHE")
    else:
        plot_openfhe_vs_seal(micro, seal, "OpenFHE")

    write_report(target, micro, microfixed, model, mk, paillier, seal, net)
    print(f"wrote plots and summary to {PLOTS_DIR}")


if __name__ == "__main__":
    main()
