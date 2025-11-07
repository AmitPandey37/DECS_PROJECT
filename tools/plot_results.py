#!/usr/bin/env python3
import csv
import os
from collections import defaultdict

import matplotlib
matplotlib.use("Agg")  # headless
import matplotlib.pyplot as plt


def load_rows(path: str):
    rows = []
    with open(path, newline="") as f:
        r = csv.DictReader(f)
        for row in r:
            # normalize types
            row["threads"] = int(row["threads"]) if row.get("threads") else 0
            row["throughput"] = float(row["throughput"]) if row.get("throughput") else 0.0
            row["resp_ms"] = float(row["resp_ms"]) if row.get("resp_ms") else 0.0
            rows.append(row)
    return rows


def group_by_workload(rows):
    g = defaultdict(list)
    for row in rows:
        g[row["workload"]].append(row)
    for wl in g:
        g[wl].sort(key=lambda r: r["threads"])  # sort by load level
    return g


def plot_workload(wl: str, rows, outdir: str):
    threads = [r["threads"] for r in rows]
    thrpt = [r["throughput"] for r in rows]
    lat = [r["resp_ms"] for r in rows]

    # throughput
    plt.figure()
    plt.plot(threads, thrpt, marker="o")
    plt.title(f"Throughput vs Threads ({wl})")
    plt.xlabel("Threads")
    plt.ylabel("Throughput (req/s)")
    plt.grid(True, linestyle=":", alpha=0.5)
    plt.tight_layout()
    plt.savefig(os.path.join(outdir, f"throughput_{wl}.png"), dpi=150)
    plt.close()

    # latency
    plt.figure()
    plt.plot(threads, lat, marker="o")
    plt.title(f"Avg Response Time vs Threads ({wl})")
    plt.xlabel("Threads")
    plt.ylabel("Avg Response Time (ms)")
    plt.grid(True, linestyle=":", alpha=0.5)
    plt.tight_layout()
    plt.savefig(os.path.join(outdir, f"latency_{wl}.png"), dpi=150)
    plt.close()


def main():
    results = os.environ.get("KV_RESULTS", "results.csv")
    outdir = os.environ.get("KV_PLOTS", "plots")
    os.makedirs(outdir, exist_ok=True)

    rows = load_rows(results)
    if not rows:
        raise SystemExit(f"no rows found in {results}")
    grouped = group_by_workload(rows)
    for wl, wr in grouped.items():
        plot_workload(wl, wr, outdir)
    print(f"Wrote plots to: {outdir}")


if __name__ == "__main__":
    main()

