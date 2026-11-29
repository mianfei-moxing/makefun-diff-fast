#!/usr/bin/env python3
import json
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


def main():
    kit_dir, workspace, start_seed, count, repeats = sys.argv[1:6]
    start_seed = int(start_seed)
    count = int(count)
    repeats = int(repeats)

    wanted = [
        "base",
        "o2",
        "o3",
        "oz",
        "nowill",
        "noalloc",
        "emit16",
        "emit16-o2",
        "emit16-noalloc-ht17",
        "ht17",
    ]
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
