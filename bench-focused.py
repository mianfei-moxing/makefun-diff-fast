#!/usr/bin/env python3
import json
import math
import os
import pathlib
import resource
import shutil
import statistics
import subprocess
import sys


def child_cpu_us(command, cwd):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    subprocess.run(
        command,
        cwd=cwd,
        check=True,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    return (
        after.ru_utime
        - before.ru_utime
        + after.ru_stime
        - before.ru_stime
    ) * 1_000_000


def median(values):
    return statistics.median(values)


def trimmed_mean(values):
    ordered = sorted(values)
    trim = max(1, len(ordered) // 20)
    return statistics.mean(ordered[trim:-trim])


def paired_net_stats(blocks, name):
    base_net = []
    candidate_net = []
    relative_gains = []
    for block in blocks:
        null_us = block["null"]
        base_us = max(0.0, block["base"] - null_us)
        candidate_us = max(0.0, block[name] - null_us)
        base_net.append(base_us)
        candidate_net.append(candidate_us)
        if base_us > 0:
            relative_gains.append((base_us - candidate_us) / base_us)

    differences = [
        base_us - candidate_us
        for base_us, candidate_us in zip(base_net, candidate_net)
    ]
    mean_difference = statistics.mean(differences)
    stdev = statistics.stdev(differences)
    standard_error = stdev / math.sqrt(len(differences))
    t_statistic = mean_difference / standard_error if standard_error else math.inf
    one_sided_p = 0.5 * (1.0 - math.erf(t_statistic / math.sqrt(2.0)))
    margin = 1.96 * standard_error
    return {
        "base_net": median(base_net),
        "candidate_net": median(candidate_net),
        "median_gain_pct": 100.0 * median(relative_gains),
        "mean_gain_us": mean_difference,
        "ci95_low_us": mean_difference - margin,
        "ci95_high_us": mean_difference + margin,
        "wins": sum(difference > 0 for difference in differences),
        "samples": len(differences),
        "one_sided_p": one_sided_p,
    }


def main():
    kit_dir, workspace, start_seed, count, repeats = sys.argv[1:6]
    start_seed = int(start_seed)
    count = int(count)
    repeats = int(repeats)

    wanted = os.environ["BENCH_CANDIDATES"].split(",")
    candidates = {}
    for name in wanted:
        path = pathlib.Path(workspace, f"candidate-{name}.node")
        if not path.exists():
            raise FileNotFoundError(path)
        candidates[name] = ["node", str(path)]

    with open("/tmp/makefun-null.cjs", "w", encoding="ascii") as handle:
        handle.write("'use strict';\n")
    candidates = {"null": ["node", "/tmp/makefun-null.cjs"], **candidates}

    values = {name: [] for name in candidates}
    blocks = []
    names = list(candidates)
    for seed_index in range(start_seed, start_seed + count):
        seed = f"{seed_index:064x}"
        shutil.rmtree("/tmp/makefun-bench-input", ignore_errors=True)
        shutil.rmtree("/tmp/makefun-bench-output", ignore_errors=True)
        os.makedirs("/tmp/makefun-bench-input", exist_ok=True)
        with open("/tmp/makefun-bench-input/seed.json", "w", encoding="ascii") as handle:
            handle.write(
                '{"schema":"agent-fun/instance-seed/v1","seed":"'
                + seed
                + '"}\n'
            )

        env = os.environ.copy()
        env["MAKEFUN_INPUT_DIR"] = "/tmp/makefun-bench-input"
        env["MAKEFUN_OUTPUT_DIR"] = "/tmp/makefun-bench-output"
        subprocess.run(
            ["node", os.path.join(kit_dir, "program/generator/draw.ts")],
            check=True,
            env=env,
            stdout=subprocess.DEVNULL,
        )
        shutil.copyfile(
            "/tmp/makefun-bench-output/input/cases.json",
            "/input/cases.json",
        )
        with open(
            "/tmp/makefun-bench-output/reference/expected.json",
            "r",
            encoding="utf-8",
        ) as handle:
            expected = [case["output"] for case in json.load(handle)["cases"]]

        for repeat in range(repeats):
            block = {}
            offset = (seed_index * repeats + repeat) % len(names)
            for name in names[offset:] + names[:offset]:
                path = "/output/answers.json"
                try:
                    os.remove(path)
                except FileNotFoundError:
                    pass
                elapsed = child_cpu_us(candidates[name], workspace)
                values[name].append(elapsed)
                block[name] = elapsed
                if name != "null":
                    with open(path, "r", encoding="utf-8") as handle:
                        if json.load(handle) != expected:
                            raise RuntimeError(f"{name} differs on seed {seed_index}")
            blocks.append(block)

    print("seeds", count, "repeats", repeats, "blocks", len(blocks))
    for name in candidates:
        raw = values[name]
        print(
            name,
            "median_us",
            round(median(raw), 1),
            "trimmed_mean_us",
            round(trimmed_mean(raw), 1),
            "min_us",
            round(min(raw), 1),
            "max_us",
            round(max(raw), 1),
        )

    print("paired_net_of_null")
    for name in wanted:
        stats = paired_net_stats(blocks, name)
        print(
            name,
            "base_net_us",
            round(stats["base_net"], 1),
            "candidate_net_us",
            round(stats["candidate_net"], 1),
            "median_gain_pct",
            round(stats["median_gain_pct"], 3),
            "mean_gain_us",
            round(stats["mean_gain_us"], 3),
            "ci95_us",
            (round(stats["ci95_low_us"], 3), round(stats["ci95_high_us"], 3)),
            "wins",
            stats["wins"],
            "of",
            stats["samples"],
            "one_sided_p",
            f"{stats['one_sided_p']:.6g}",
        )

    print("paired_speedup_vs_base")
    for name in wanted:
        ratios = [
            block["base"] / block[name]
            for block in blocks
            if block["base"] > 0 and block[name] > 0
        ]
        wins = sum(value > 1 for value in ratios)
        print(
            name,
            "median",
            round(median(ratios), 5),
            "trimmed_mean",
            round(trimmed_mean(ratios), 5),
            "wins",
            wins,
            "of",
            len(ratios),
        )


if __name__ == "__main__":
    main()
