from analyze import initial, groups, read, stats, summarize, quantiles, results, table
import math, re
from matrix import graphs
from xml.etree import ElementTree as ET


def latency():
    summarize(4, "boundary", "hints", "n seed hint", "CD")
    with (results / "exp4/latency.csv").open("w") as out:
        keys = "n seed hint version"
        write = table(
            out,
            keys + " p50_ns p95_ns p99_ns max_ns argmax ns4095 ns4096 ns4097 ns4098",
        )
        for key, rows in groups(read("exp4/trace.csv"), keys).items():
            n = int(key[0])
            assert [int(r["submit"]) for r in rows] == list(range(1, n + 1))
            ns = [int(r["ns"]) for r in rows]
            assert min(ns) > 0
            q = quantiles(ns, n=100, method="inclusive")
            write(
                [
                    *key,
                    q[49],
                    q[94],
                    q[98],
                    max(ns),
                    ns.index(max(ns)) + 1,
                    *ns[4094:4098],
                    *([""] if n == 4097 else []),
                ]
            )


def memory():
    summarize(5, "grain", "performance", "n family seed workers tasks us", "BD")
    keys = "version scenario seed release"
    with (results / "exp5/reuse.csv").open("w") as out:
        write = table(
            out,
            keys
            + " first_ns last_ns median_ns iqr_ns release_total_ns total_ns batches_per_s first_rss_kib final_rss_kib hwm_kib states capacity_or_buckets chunks after_states after_capacity_or_buckets after_chunks",
        )
        for key, rows in groups(read("exp5/memory.csv"), keys).items():
            v, scenario, s, release = key
            sizes = [64] * 1000 if scenario == "steady" else [128, 8192, 128] * 50
            assert [int(r["n"]) for r in rows] == sizes
            assert [int(r["wave"]) for r in rows] == list(range(1, len(sizes) + 1))
            total = 0
            for r in rows:
                total += int(r["n"])
                assert int(r["states"]) == (total if v == "B" else 0)
                if int(release):
                    total = 0
                    assert int(r["after_states"]) == int(r["after_chunks"]) == 0
                assert int(r["rss_kib"]) > 0
            times = [int(r["wall_ns"]) + int(r["release_ns"]) for r in rows]
            last = rows[-1]
            write(
                [
                    *key,
                    times[0],
                    times[-1],
                    *stats(times),
                    sum(int(r["release_ns"]) for r in rows),
                    sum(times),
                    round(sum(sizes) * 1e9 / sum(times)),
                    rows[0]["rss_kib"],
                    last["after_rss_kib"],
                    last["after_hwm_kib"],
                    *[
                        last[k]
                        for k in "states capacity_or_buckets chunks after_states after_capacity_or_buckets after_chunks".split()
                    ],
                ]
            )


def audit_paths():
    for path in ["exp3/paths.csv", "exp4/events.csv"]:
        for r in read(path):

            def i(k):
                return int(r[k])

            half = r["family"] == "half"
            second = path.startswith("exp4") and not half and i("wave") == 2
            n = 128 if second else i("n")
            assert i("bitmask_submits") + i("fallback_submits") == n
            assert 0 < i("peak_pending") <= n and i("peak_window_slots") <= 4096
            assert i("registered_edges") <= i("input_edges")
            if r["mode"] == "natural":
                continue
            assert i("input_edges") == i("registered_edges")
            hint = i("hint") and not second
            direct = hint and n > 2560
            bits = 0 if direct else min(n, 4096)
            assert i("peak_window_slots") == i("bitmask_submits") == bits
            assert i("reserved_chunks") == (math.ceil(bits / 64) if hint else 0)
            limit = 2560 if i("hint") else 4096
            retained = math.ceil(i("n") / 64) if i("n") <= limit else 0
            assert i("chunks") == (max(2, retained) if second else retained)
            moving = n > 4096 and not direct
            assert i("migration_count") == int(moving)
            assert i("trigger") == (4097 if moving else 0)
            assert i("copied") == (
                (2048 if half and r["version"] == "C" else 4096) if moving else 0
            )
            if moving:
                assert (
                    i("peak_bytes") >= 2097152 and i("lock_ns") >= i("migration_ns") > 0
                )
                if half:
                    assert i("rebuilt") == 2047
                if r["family"] == "k4":
                    assert i("rebuilt") == 16374
            else:
                assert not i("rebuilt")


def profiles():
    pats = [
        r"malloc|free|operator new|operator delete",
        r"pthread_mutex|pthread_cond|futex",
        r"memset",
        r"completeBatchBitmask",
        r"migrateBitmask",
        r"compute|Job::executeTask",
    ]
    for exp, count in [(2, 8), (3, 4), (5, 1)]:
        d = results / f"exp{exp}/profiles"
        paths = sorted(d.glob("*.folded"))
        if exp == 3:
            # A later run may choose different extrema. Keep older captures intact.
            rows = read("exp3/controlled.csv")
            paths = []
            for pick in (min, max):
                r = pick(rows, key=lambda x: float(x["B_D"]))
                for v in "BD":
                    paths.append(d / f"{v}_{r['n']}_{r['family']}_{r['seed']}.folded")
            paths.sort()
        assert len(paths) == count, (d, len(paths))
        with (d / "summary.csv").open("w") as out:
            write = table(
                out,
                "name samples allocation_pct sync_pct memset_pct complete_bits_pct migrate_pct callback_pct ipc L1_misses_per_kinst",
            )
            for path in paths:
                stacks = [line.rsplit(" ", 1) for line in path.read_text().splitlines()]
                total = sum(int(x) for _, x in stacks)
                assert total >= 100
                root = ET.parse(path.with_suffix(".svg"))
                assert root.find(".//{*}script") is not None
                assert any(
                    f"{total:,} samples" in (t.text or "")
                    for t in root.findall(".//{*}title")
                )
                pct = [
                    round(
                        100 * sum(int(x) for s, x in stacks if re.search(p, s)) / total,
                        2,
                    )
                    for p in pats
                ]
                counters = ["", ""]
                if path.name.startswith("M"):
                    lines = [
                        l
                        for l in path.with_suffix(".stat").read_text().splitlines()
                        if ",," in l
                    ]
                    cycles, ins, l1 = [int(l.split(",")[0]) for l in lines[:3]]
                    counters = [round(ins / cycles, 3), round(1000 * l1 / ins, 3)]
                write([path.stem, total, *pct, *counters])


def audit():
    datasets = {
        "exp2/summary": 125,
        "exp2/pool": 66,
        "exp3/natural": 87,
        "exp3/controlled": 87,
        "exp3/paths": 348,
        "exp4/events": 440,
        "exp4/hints": 100,
        "exp4/latency": 40,
        "exp5/reuse": 80,
        "exp5/performance": 108,
    }
    for src, n in datasets.items():
        rows = read(src + ".csv")
        assert len(rows) == n, (src, len(rows))
    for src, sizes_, ks in [
        ("exp2/summary", [64, 256, 1024, 2048, 4096], [1, 4, 16, 32]),
        ("exp3/natural", [64, 256, 1024, 2048, 4096, 8192], [4, 32]),
        ("exp3/controlled", [64, 256, 1024, 2048, 4096, 8192], [4, 32]),
    ]:
        assert {
            (int(r["n"]), r["family"], int(r["seed"])) for r in read(src + ".csv")
        } == set(graphs(sizes_, ks, True))
    assert [int(r["target_ns"]) for r in read("exp5/calibration.csv")] == [
        1000,
        10000,
        100000,
    ]
    for r in read("exp5/calibration.csv"):
        assert abs(float(r["measured_ns"]) / int(r["target_ns"]) - 1) < 0.1


if __name__ == "__main__":
    initial()
    audit_paths()
    latency()
    memory()
    summarize(3, "refine", "crossings", "n family seed mode", "BD")
    audit()
    profiles()
    print("validated Lab 03–06")
