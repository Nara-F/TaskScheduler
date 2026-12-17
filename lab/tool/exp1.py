"""Run from repository root after bash lab/tool/build_ab.sh."""
import csv
import itertools
import subprocess
import sys
from pathlib import Path
from statistics import median, quantiles

BUILD = Path("build/exp1")
OUT = Path("lab/results/exp1")


def measure(version, graph, mode, workers):
    output = subprocess.check_output([
        BUILD / version / "bench", "--path", graph, "--mode", mode,
        "--worker", str(workers), "--wr", "3", "--rounds", "20"
    ], text=True, timeout=60)
    rows = list(csv.DictReader(output.splitlines()[:-1]))
    if [int(row["round"]) for row in rows] != list(range(1, 21)):
        raise ValueError("incomplete benchmark")
    times = [int(row["wall_ns"]) for row in rows]
    if min(times) <= 0 or any(int(row["reserve_ns"]) for row in rows):
        raise ValueError("invalid timing")
    q1, _, q3 = quantiles(times, n=4, method="inclusive")
    return times, median(times), q3 - q1


def run():
    OUT.mkdir(parents=True, exist_ok=True)
    graphs = [("chain", 0, 0), ("fanout", 0, 0)]
    graphs.extend(itertools.product(["random_k"], [4, 32], [11, 23, 37, 53, 71]))
    with (OUT / "ab_baseline.csv").open("w") as summary, (OUT / "rounds.csv").open("w") as raw:
        table = csv.writer(summary, lineterminator="\n")
        samples = csv.writer(raw, lineterminator="\n")
        keys = ["n", "family", "k", "seed", "mode", "workers"]
        table.writerow(keys + ["A_ns", "A_iqr_ns", "B_ns", "B_iqr_ns", "A_ms", "A_ns_per_batch", "A_over_B"])
        samples.writerow(keys + ["version"] + list(range(1, 21)))
        for n, (family, k, seed) in itertools.product([256, 1024, 4096], graphs):
            graph = BUILD / f"{family}_{n}_k{k}_s{seed}.json"
            subprocess.run([sys.executable, "lab/tool/gen_workload.py", "--family", family,
                            "--n", str(n), "--k", str(k), "--seed", str(seed), "--out", graph],
                           check=True)
            for mode, workers in itertools.product(["natural", "controlled"], [1, 4]):
                key = [n, family, k, seed, mode, workers]
                stats = {}
                for version in ("AB" if (seed + n.bit_length() + workers // 4) % 2 else "BA"):
                    times, center, spread = measure(version, graph, mode, workers)
                    samples.writerow(key + [version] + times)
                    stats[version] = center, spread
                a, b = stats["A"][0], stats["B"][0]
                table.writerow(key + [*stats["A"], *stats["B"], a / 1e6, a / n, round(a / b, 5)])


if __name__ == "__main__":
    run()
