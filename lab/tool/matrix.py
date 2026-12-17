import csv, random, subprocess, os
from pathlib import Path

build = Path("build/suite")
results = Path("lab/results")
seeds = [11, 23, 37, 53, 71]


def graphs(sizes, ks, prop=False):
    for n in sizes:
        yield n, "chain", 0
        yield n, "fanout", 0
        for k in ks:
            for s in seeds:
                yield n, f"k{k}", s
        if prop and n in (256, 1024, 4096):
            for s in seeds:
                yield n, "prop", s


def graph(n, f, s):
    path = build / f"{n}_{f}_{s}.txt"
    if not path.exists():
        rng = random.Random(s)
        with path.open("w") as out:
            print(n, file=out)
            for i in range(n):
                if not i:
                    ps = []
                elif f == "chain":
                    ps = [i - 1]
                elif f == "fanout":
                    ps = [0]
                else:
                    ps = rng.sample(
                        range(i), max(1, i // 8) if f == "prop" else min(i, int(f[1:]))
                    )
                print(len(ps), *ps, file=out)
    return str(path)


def table(out, header):
    writer = csv.writer(out, lineterminator="\n")
    writer.writerow(header.split())
    return writer.writerow


def output(*args):
    return (
        subprocess.check_output(list(map(str, args)), text=True, timeout=300)
        .strip()
        .splitlines()
    )


def kernels():
    import threading

    lock = threading.Lock()
    from concurrent.futures import ThreadPoolExecutor

    jobs = list(graphs([64, 256, 1024, 2048, 4096], [1, 4, 16, 32], True))
    cores = os.getenv("KERNEL_CPUS", "0,1,2,3,9").split(",")

    def worker(pair):
        j, g = pair
        path = graph(*g)
        rows = []
        for m in (1, 2, 3):
            pre = ["taskset", "-c", cores[j % len(cores)]]
            diag = output(*pre, build / "heap", path, m, 1)[0].split(",")
            for r, line in enumerate(output(*pre, build / "kernel", path, m, 20)):
                rows.append([*g, m, r, *diag, *line.split(",")])
        return rows

    with (results / "exp2/kernel.csv").open("w", buffering=1) as out:
        write = table(
            out,
            "n family seed mode round peak_bytes scanned_words empty_words checksum iterations build_sum_ns propagate_sum_ns reset_sum_ns checksum_sum",
        )

        def shard(i):
            for j in range(i, len(jobs), len(cores)):
                rows = worker((j, jobs[j]))
                with lock:
                    for row in rows:
                        write(row)

        with ThreadPoolExecutor(len(cores)) as pool:
            list(pool.map(shard, range(len(cores))))


if __name__ == "__main__":
    kernels()
