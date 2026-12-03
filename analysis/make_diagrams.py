#!/usr/bin/env python3
"""Draws the emulated topology and the message sequence of the end-to-end round.

Usage: make_diagrams.py <output_dir>
"""
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import FancyArrowPatch, FancyBboxPatch

plt.rcParams.update({
    "font.family": ["Nimbus Sans", "Liberation Sans", "DejaVu Sans"],
    "mathtext.fontset": "custom",
    "mathtext.rm": "Nimbus Sans",
    "mathtext.it": "Nimbus Sans:italic",
    "mathtext.bf": "Nimbus Sans:bold",
})

INK = "#222222"
MUTED = "#555555"
FILL = "#eef2f7"
FILL_NET = "#f6f6f6"
UP = "#1f5fa8"
DOWN = "#b3541e"
TOP = 6.4


def box(ax, x, y, w, h, title, lines=(), fill=FILL, title_size=10):
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.02,rounding_size=0.08",
                                fc=fill, ec=INK, lw=1.0))
    ax.text(x + w / 2, y + h - 0.16, title, ha="center", va="top", fontsize=title_size,
            fontweight="bold", color=INK)
    for i, line in enumerate(lines):
        ax.text(x + w / 2, y + h - 0.48 - 0.26 * i, line, ha="center", va="top", fontsize=8.5,
                color=MUTED)


def arrow(ax, start, end, color=INK, lw=1.3, style="-|>"):
    ax.add_patch(FancyArrowPatch(start, end, arrowstyle=style, mutation_scale=11, lw=lw,
                                 color=color, shrinkA=0, shrinkB=0))


def topology(path):
    fig, ax = plt.subplots(figsize=(8.6, 4.3))
    ax.set_xlim(0, 10)
    ax.set_ylim(0, 5)
    ax.axis("off")

    ax.add_patch(FancyBboxPatch((0.15, 0.15), 9.7, 4.7, boxstyle="round,pad=0.02,rounding_size=0.1",
                                fc="white", ec=MUTED, lw=0.9, ls="--"))
    ax.text(0.35, 4.72, "Máquina hospedeira (x86), rede virtual do Docker", ha="left", va="top",
            fontsize=9, color=MUTED)

    box(ax, 0.6, 1.45, 2.9, 2.1, "Agregador",
        ["contêiner", "uma classe HTB por cliente", "(limite de taxa)",
         "netem por classe (atraso)", "uma thread por conexão"])

    names = ["Cliente 1", "Cliente 2", "Cliente K"]
    ys = [3.35, 2.05, 0.55]
    for name, y in zip(names, ys):
        box(ax, 6.7, y, 2.7, 1.05, name, ["contêiner, netem (taxa e atraso)"])
        mid = y + 0.525
        target = 1.45 + 2.1 * (mid - 0.3) / 4.4 - 0.2
        arrow(ax, (6.7, mid + 0.12), (3.5, target + 0.42), color=UP)
        arrow(ax, (3.5, target + 0.20), (6.7, mid - 0.12), color=DOWN)
    ax.text(8.05, 1.80, "...", ha="center", va="center", fontsize=14, color=MUTED)

    ax.plot([4.05, 4.45], [0.62, 0.62], color=UP, lw=1.6)
    ax.text(4.55, 0.62, "subida: limitada no cliente", va="center", fontsize=8.5, color=INK)
    ax.plot([4.05, 4.45], [0.36, 0.36], color=DOWN, lw=1.6)
    ax.text(4.55, 0.36, "descida: limitada no agregador", va="center", fontsize=8.5, color=INK)
    ax.text(5.1, 4.25, "conexões TCP persistentes", ha="center", va="center", fontsize=8.5,
            color=MUTED)

    fig.tight_layout(pad=0.2)
    fig.savefig(path, dpi=170)
    plt.close(fig)


def sequence_panel(ax, title, steps):
    left, right = 1.6, 6.4
    step = 0.62
    top = TOP
    bottom = top - 0.35 - step * (len(steps) - 1) - 0.35
    ax.set_xlim(0, 8)
    ax.set_ylim(-0.1, top + 1.3)
    ax.axis("off")
    ax.text(4.0, top + 1.15, title, ha="center", va="center", fontsize=10.5, fontweight="bold",
            color=INK)
    for x, name in ((left, "Agregador"), (right, "Cliente $i$")):
        ax.add_patch(FancyBboxPatch((x - 0.85, top + 0.15), 1.7, 0.5,
                                    boxstyle="round,pad=0.02,rounding_size=0.06", fc=FILL, ec=INK,
                                    lw=1.0))
        ax.text(x, top + 0.4, name, ha="center", va="center", fontsize=9.5, color=INK)
        ax.plot([x, x], [bottom, top + 0.15], color=MUTED, lw=0.9, ls=(0, (4, 3)))

    y = top - 0.35
    number = 0
    for kind, text in steps:
        if kind == "down":
            number += 1
            arrow(ax, (left, y), (right, y), color=DOWN)
            ax.text((left + right) / 2, y + 0.12, f"{number}. {text}", ha="center", va="bottom",
                    fontsize=8.8, color=INK)
        elif kind == "up":
            number += 1
            arrow(ax, (right, y), (left, y), color=UP)
            ax.text((left + right) / 2, y + 0.12, f"{number}. {text}", ha="center", va="bottom",
                    fontsize=8.8, color=INK)
        elif kind == "server":
            ax.text(left - 0.12, y, text, ha="right", va="center", fontsize=8.3, color=MUTED,
                    style="italic")
            ax.plot([left - 0.06, left + 0.06], [y, y], color=INK, lw=3)
        else:
            ax.text(right + 0.12, y, text, ha="left", va="center", fontsize=8.3, color=MUTED,
                    style="italic")
            ax.plot([right - 0.06, right + 0.06], [y, y], color=INK, lw=3)
        y -= step


def sequence(path):
    single = [
        ("down", "início"),
        ("client", "cifra"),
        ("up", "atualização cifrada"),
        ("server", "soma"),
        ("down", "agregado cifrado"),
        ("client", "decifra"),
        ("up", "confirmação"),
    ]
    threshold = [
        ("down", "início"),
        ("client", "cifra"),
        ("up", "atualização cifrada"),
        ("server", "soma"),
        ("down", "agregado cifrado"),
        ("client", "parcial"),
        ("up", "decifragem parcial"),
        ("server", "fusão"),
        ("down", "agregado em claro"),
        ("up", "confirmação"),
    ]
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(9.6, 4.5))
    sequence_panel(ax1, "(a) Chave única: 4 mensagens", single)
    sequence_panel(ax2, "(b) Chave coletiva: 6 mensagens", threshold)
    fig.tight_layout(pad=0.3, w_pad=1.5)
    fig.savefig(path, dpi=170)
    plt.close(fig)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    topology(os.path.join(out, "net_topology.png"))
    sequence(os.path.join(out, "net_sequence.png"))


if __name__ == "__main__":
    main()
