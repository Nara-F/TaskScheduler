import argparse as ag
import json
import random
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
from run_tests import validate_config


def parse_args():
    parser = ag.ArgumentParser()

    parser.add_argument(
        "--family",
        required=True,
        choices=["chain", "fanout", "random_k", "prop"],
    )
    parser.add_argument("--n", required=True, type=int)
    parser.add_argument("--k", default=4, type=int)
    parser.add_argument("--seed", type=int, default=1027)
    parser.add_argument("--out", type=Path, required=True)

    return parser.parse_args()


def generate_edges(args):
    family = args.family
    n = args.n
    k = args.k
    seed = args.seed
    if n < 1:
        return []

    edges = []

    match family:
        case "chain":
            for i in range(1, n):
                edges.append([i - 1, i])
        case "fanout":
            for i in range(1, n):
                edges.append([0, i])
        case "random_k":
            if k < 1:
                raise ValueError("--k must be >= 1")
            rng = random.Random(seed)
            for i in range(1, n):
                pre = min(i, k)
                for j in rng.sample(range(i), pre):
                    edges.append([j, i])
            edges.sort()
        case "prop":
            rng = random.Random(seed)
            for i in range(1, n):
                pre = max(1, i // 8)
                for j in rng.sample(range(i), pre):
                    edges.append([j, i])
            edges.sort()

    return edges


def generate_weights(args):
    n = args.n
    weights = []
    for i in range(n):
        weights.append([0])

    return weights


if __name__ == "__main__":
    args = parse_args()

    edges = generate_edges(args)
    weights = generate_weights(args)
    order = list(range(args.n))

    js = {
        "version": 1,
        "weights": weights,
        "edges": edges,
        "order": order,
    }

    js = validate_config(js)

    e = len(js["edges"])
    n = len(js["weights"])
    avg_indeg = e / n
    density = 2.0 * e / (n * (n - 1)) if n > 1 else 0.0

    print(
        f"path_saved = {args.out} family = {args.family} "
        f"N = {n} E = {e} avg_indeg = {avg_indeg:.3f} density = {density:.6f}"
    )

    out = args.out
    out.parent.mkdir(parents=True, exist_ok=True)
    text = json.dumps(js, separators=(",", ":"))
    out.write_text(text + "\n")
    print("[JSON WRITING DONE]")
