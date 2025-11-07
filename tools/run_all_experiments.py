#!/usr/bin/env python3
import subprocess
import csv
import os

ADDR = os.environ.get("KV_ADDR", "http://127.0.0.1:8080")
THREAD_LEVELS = [4, 8, 16, 32, 64]
WORKLOADS = ["putall", "getall", "getpopular", "mixed"]
DURATION = int(os.environ.get("KV_DURATION", "30"))
POPULAR = int(os.environ.get("KV_POPULAR_KEYS", "256"))
KEYSPACE = int(os.environ.get("KV_KEYSPACE_PER_THREAD", "8192"))
LOADGEN = os.environ.get("KV_LOADGEN", "./loadgen")
WARM_THREADS = int(os.environ.get("KV_MAX_THREADS", str(max(THREAD_LEVELS))))


def prepare_workload(workload: str) -> None:
    if workload == "getall":
        cmd = [
            LOADGEN, "--addr", ADDR,
            "--threads", str(WARM_THREADS),
            "--duration", "1",
            "--workload", workload,
            "--keyspace", str(KEYSPACE),
            "--prepare-only",
        ]
        subprocess.run(cmd, check=True)
    elif workload == "getpopular":
        cmd = [
            LOADGEN, "--addr", ADDR,
            "--threads", "1",
            "--duration", "1",
            "--workload", workload,
            "--popular", str(POPULAR),
            "--prepare-only",
        ]
        subprocess.run(cmd, check=True)


def run_loadgen(workload: str, threads: int):
    cmd = [
        LOADGEN, "--addr", ADDR,
        "--threads", str(threads),
        "--duration", str(DURATION),
        "--workload", workload,
        "--keyspace", str(KEYSPACE),
        "--popular", str(POPULAR),
        "--skip-warm",
    ]
    return subprocess.run(cmd, capture_output=True, text=True, check=True)


rows = []
for workload in WORKLOADS:
    if workload in ("getall", "getpopular"):
        prepare_workload(workload)

    for threads in THREAD_LEVELS:
        print(f"Running {workload} with {threads} threads for {DURATION}s ...", flush=True)
        completed = run_loadgen(workload, threads)
        succ = fail = thrpt = rt = None
        for line in completed.stdout.splitlines():
            line = line.strip()
            if line.startswith("Successful requests:"):
                succ = int(line.split(":", 1)[1])
            elif line.startswith("Failed requests:"):
                fail = int(line.split(":", 1)[1])
            elif line.startswith("Average throughput:"):
                parts = line.split()
                thrpt = float(parts[2])
            elif line.startswith("Average response time:"):
                parts = line.split()
                rt = float(parts[3])
        rows.append({
            "workload": workload,
            "threads": threads,
            "success": succ,
            "fail": fail,
            "throughput": thrpt,
            "resp_ms": rt,
        })

with open("results.csv", "w", newline="") as f:
    writer = csv.DictWriter(f, fieldnames=["workload", "threads", "success", "fail", "throughput", "resp_ms"])
    writer.writeheader()
    for row in rows:
        writer.writerow(row)

print("Wrote results.csv")
