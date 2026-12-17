"""Regenerate the report figures from checked summary tables."""

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import ScalarFormatter
from analyze import groups, read, med, results

plt.rcParams.update(
    {
        "axes.spines.top": False,
        "axes.spines.right": False,
        "font.size": 10,
        "axes.titleweight": "bold",
        "svg.fonttype": "none",
        "svg.hashsalt": "taskscheduler",
    }
)
colors = dict(
    zip(
        ("chain", "fanout", "k1", "k4", "k16", "k32", "prop"),
        ["#2163ac", "#bc4220", "#588844", "#793892", "#ca6c00", "#048683", "#ac3271"],
    )
)


def finish(fig, path):
    fig.tight_layout()
    fig.savefig(results / path, metadata={"Date": None}, bbox_inches="tight")
    target = results / path
    target.write_text("".join(line.rstrip() + "\n" for line in target.read_text().splitlines()))
    plt.close(fig)


def curve(ax, rows, metric, title):
    for (family,), rs in groups(rows, "family").items():
        pairs = sorted(
            (int(n), med(data, metric)) for (n,), data in groups(rs, "n").items()
        )
        ax.plot(*zip(*pairs), marker="o", ms=4, label=family, color=colors[family])
        if metric == "B_D":
            # Highlight the measured endpoints bracketing each crossing.
            for left, right in zip(pairs, pairs[1:]):
                if (left[1] - 1) * (right[1] - 1) <= 0:
                    ax.scatter(*zip(left, right), s=68, facecolors="none",
                               edgecolors=colors[family], linewidths=1.2)
    ax.set_title(title, loc="left")
    ax.axhline(1, color="#344454", lw=1, ls="--")
    ax.set_xscale("log", base=2)
    ax.set_xticks(sorted(set(int(r["n"]) for r in rows)))
    ax.xaxis.set_major_formatter(ScalarFormatter())
    ax.grid(axis="y", alpha=0.2)
    ax.set_xlabel("Batches (N)")
    ax.set_ylabel("Median paired speedup")
    ax.legend(frameon=False, ncol=4, fontsize=9)


for key, title in [
    ("M1_M2", "Hash index / direct index"),
    ("M2_M3", "Adjacency list / chunked bitmap"),
]:
    fig, ax = plt.subplots(figsize=(8, 4))
    curve(ax, read("exp2/summary.csv"), key, title)
    if key == "M2_M3":
        ax.set_yscale("log", base=2)
        ax.set_yticks([0.05, 0.1, 0.25, 0.5, 1, 2, 4])
        ax.yaxis.set_major_formatter(ScalarFormatter())
    finish(fig, f"exp2/{key}.svg")
for mode in ["natural", "controlled"]:
    rows = read("exp3/" + mode + ".csv")
    fig, ax = plt.subplots(figsize=(8, 4.5))
    curve(ax, rows, "B_D", mode.capitalize() + " submission   /   B vs D")
    ax.axhspan(0.95, 1.05, color="#8398a9", alpha=0.14)
    finish(fig, f"exp3/{mode}.svg")
    fig, axes = plt.subplots(2, 3, figsize=(12, 6))
    for ax, ((family,), rs) in zip(axes.flat, groups(rows, "family").items()):
        for v in "ABCD":
            pairs = sorted(
                (int(n), med(data, v + "_ns") / 1e6)
                for (n,), data in groups(rs, "n").items()
            )
            ax.plot(*zip(*pairs), marker="o", ms=3, label=v)
        ax.set_xscale("log", base=2)
        ax.set_yscale("log")
        ax.set_xticks([p[0] for p in pairs])
        ax.xaxis.set_major_formatter(ScalarFormatter())
        ax.tick_params(labelsize=8)
        ax.set_title(family, loc="left")
        ax.grid(axis="y", alpha=0.2)
    axes.flat[-1].axis("off")
    axes.flat[-1].legend(
        *axes.flat[0].get_legend_handles_labels(), loc="center", ncol=2, frameon=False
    )
    fig.suptitle(
        mode.capitalize() + " submission   /   median wall time (ms) by batch count",
        fontsize=14,
    )
    finish(fig, f"exp3/{mode}_times.svg")
fig, axes = plt.subplots(1, 2, figsize=(10, 4), sharey=True)
for ax, v in zip(axes, "CD"):
    for h, label in [("0", "Streaming"), ("1", "Exact hint")]:
        rows = [
            r
            for r in read("exp4/trace.csv")
            if r["version"] == v
            and r["hint"] == h
            and r["n"] == "8192"
            and 4092 <= int(r["submit"]) <= 4102
        ]
        pairs = sorted(
            (int(n), med(data, "ns") / 1000)
            for (n,), data in groups(rows, "submit").items()
        )
        ax.plot(*zip(*pairs), marker="o", ms=4, label=label)
    ax.set_yscale("log")
    ax.grid(axis="y", alpha=0.2)
    ax.set_xticks([4093, 4095, 4097, 4099, 4101])
    ax.set_title(v + "   /   8192 batches", loc="left")
    ax.set_xlabel("Submit call (1-based)")
    ax.legend(frameon=False)
axes[0].set_ylabel("Median latency (µs)")
finish(fig, "exp4/spike.svg")
