import os, sys, subprocess, csv
from pathlib import Path
from measure import build, results, command, graph

fg = Path(os.environ.get("FG_DIR", "build/FlameGraph"))


def capture(exp, name, args, stat=False):
    out = results / f"exp{exp}" / "profiles"
    out.mkdir(exist_ok=True)
    data = build / (name + ".data")

    def call(*cmd, **kwargs):
        subprocess.run(list(map(str, cmd)), check=True, **kwargs)

    if stat:
        call(
            "perf",
            "stat",
            "-x,",
            "-o",
            out / (name + ".stat"),
            "-e",
            "cycles:u,instructions:u,L1-dcache-load-misses:u,LLC-load-misses:u",
            "--",
            *args,
            stdout=subprocess.DEVNULL,
        )
    call(
        "perf",
        "record",
        "-e",
        "cpu-clock:u",
        "-F",
        "999",
        "-g",
        "--user-callchains",
        "--call-graph",
        "fp",
        "-o",
        data,
        "--",
        *args,
        stdout=subprocess.DEVNULL,
    )
    raw = build / (name + ".perf")
    with raw.open("w") as f:
        call("perf", "script", "-F", "-period", "-i", data, stdout=f)
    folded = out / (name + ".folded")
    with raw.open() as f, folded.open("w") as dest:
        call(fg / "stackcollapse-perf.pl", stdin=f, stdout=dest)
    with folded.open() as f, (out / (name + ".svg")).open("w") as dest:
        call(fg / "flamegraph.pl", "--title", name, stdin=f, stdout=dest)


def kernels():
    for g in [(1024, "fanout", 0), (4096, "chain", 0), (4096, "prop", 11)]:
        for m in (2, 3):
            capture(
                2,
                f"M{m}_{g[0]}_{g[1]}",
                [
                    "taskset",
                    "-c",
                    os.getenv("PROFILE_CPU", "9"),
                    build / "kernel",
                    graph(*g),
                    m,
                    23,
                ],
                True,
            )


def pools():
    for v in ("Dbits", "Dvector"):
        capture(2, v + "_2048_k32", command(v, (2048, "k32", 11), rounds=1300))
    with (results / "exp3/controlled.csv").open() as f:
        rows = list(csv.DictReader(f))
    for pick in (min, max):
        row = pick(rows, key=lambda r: float(r["B_D"]))
        g = int(row["n"]), row["family"], int(row["seed"])
        for v in "BD":
            rounds = max(30, int(3e9 / float(row[v + "_ns"])))
            capture(3, f"{v}_{g[0]}_{g[1]}_{g[2]}", command(v, g, rounds=rounds))
    with (results / "exp5/calibration.csv").open() as f:
        loops = int(next(csv.DictReader(f))["loops"])
    args = command("D", (1024, "k16", 11), "natural", 8, 1600, 1, loops)
    args[2] = os.getenv("GRAIN_CPUS", "0-8")
    capture(5, "D_1024_k16_1us_w8", args)


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        dict(kernels=kernels, pools=pools)[arg]()
