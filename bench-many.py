#!/usr/bin/env python3
import hashlib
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


def main():
    kit_dir, workspace, start_seed, count, repeats = sys.argv[1:6]
    start_seed = int(start_seed)
    count = int(count)
    repeats = int(repeats)

    candidates = {
        "null": ["node", "/tmp/makefun-null.cjs"],
        "submitted": ["node", "/tmp/reference.node"],
        "final-main": ["node", os.path.join(workspace, "main.ts")],
        "final-direct": ["node", os.path.join(workspace, "d.node")],
        "bumz": ["node", "/tmp/bench-bumz.node"],
        "adhitya": ["node", "/tmp/bench-adhitya.node"],
    }
    for path in sorted(pathlib.Path(workspace).glob("candidate-*.node")):
        candidates[path.stem] = ["node", str(path)]
    wrappers = {
        "wrap-plain": "require('" + os.path.join(workspace, "d.node") + "');\n",
        "wrap-v8": (
            "require('node:v8').setFlagsFromString('--no-incremental-marking');"
            "require('" + os.path.join(workspace, "d.node") + "');\n"
        ),
        "wrap-single": (
            "require('node:v8').setFlagsFromString("
            "'--no-incremental-marking --single-threaded-gc "
            "--no-concurrent-marking --no-concurrent-sweeping');"
            "require('" + os.path.join(workspace, "d.node") + "');\n"
        ),
    }
    for name, source in wrappers.items():
        path = f"/tmp/{name}.cjs"
        with open(path, "w", encoding="ascii") as handle:
            handle.write(source)
        candidates[name] = ["node", path]
    entry_sources = {
        "main-cjs-native": (
            "require('" + os.path.join(workspace, "d.node") + "');\n"
        ),
        "main-ts-native": (
            "require('" + os.path.join(workspace, "d.node") + "');\n"
        ),
        "main-dlopen-ts": (
            "process.dlopen({ exports: {} }, '"
            + os.path.join(workspace, "d.node")
            + "');\n"
        ),
        "null-ts": "",
    }
    for name, source in entry_sources.items():
        suffix = ".ts" if "-ts-" in name or name.startswith("null-ts") else ".cjs"
        path = f"/tmp/{name}{suffix}"
        with open(path, "w", encoding="ascii") as handle:
            handle.write(source)
        candidates[name] = ["node", path]
    symlink_target = "/tmp/main-symlink-target.cjs"
    symlink_entry = "/tmp/main-symlink-native.ts"
    with open(symlink_target, "w", encoding="ascii") as handle:
        handle.write("require('" + os.path.join(workspace, "d.node") + "');\n")
    try:
        os.remove(symlink_entry)
    except FileNotFoundError:
        pass
    os.symlink(symlink_target, symlink_entry)
    candidates["main-symlink-native"] = ["node", symlink_entry]
    repo_symlink_entry = os.path.join(workspace, "main-link.ts")
    if os.path.lexists(repo_symlink_entry):
        candidates["repo-symlink-native"] = ["node", repo_symlink_entry]
    values = {name: [] for name in candidates}
    mismatches = {name: [] for name in candidates if name != "null"}
    expected_by_seed = {}

    with open("/tmp/makefun-null.cjs", "w", encoding="ascii") as handle:
        handle.write("'use strict';\n")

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
            reference = json.load(handle)
        expected = [case["output"] for case in reference["cases"]]
        expected_hash = hashlib.sha256(
            json.dumps(expected, ensure_ascii=False).encode("utf-8")
        ).hexdigest()
        expected_by_seed[seed_index] = expected_hash

        for repeat in range(repeats):
            names = list(candidates)
            offset = (seed_index + repeat) % len(names)
            for name in names[offset:] + names[:offset]:
                path = "/output/answers.json"
                try:
                    os.remove(path)
                except FileNotFoundError:
                    pass
                elapsed = child_cpu_us(candidates[name], workspace)
                values[name].append(elapsed)
                if name.startswith("null"):
                    continue
                try:
                    with open(path, "r", encoding="utf-8") as handle:
                        actual = json.load(handle)
                except (FileNotFoundError, json.JSONDecodeError):
                    mismatches[name].append(seed_index)
                    continue
                if actual != expected:
                    mismatches[name].append(seed_index)

    print("seed_hashes", len(set(expected_by_seed.values())), "of", len(expected_by_seed))
    for name, raw in values.items():
        if not name.startswith("null"):
            print(
                name,
                "mismatches",
                len(mismatches[name]),
                mismatches[name][:12],
            )
            if mismatches[name]:
                continue
        ordered = sorted(raw)
        trim = max(1, len(ordered) // 20)
        trimmed = ordered[trim:-trim]
        print(
            name,
            "median_us",
            round(statistics.median(ordered), 1),
            "trimmed_mean_us",
            round(statistics.mean(trimmed), 1),
            "p90_us",
            round(ordered[int(len(ordered) * 0.9)], 1),
            "max_us",
            round(ordered[-1], 1),
        )


if __name__ == "__main__":
    main()
