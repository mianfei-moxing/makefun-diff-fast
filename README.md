# makefun-diff-fast

[![make.fun bounty](https://make.fun/badge/diff-speed-01-run-20261126.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun rank](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/rank.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun reward](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/reward.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)

A faster drop-in implementation of `makefun-diff` 1.0.0 for make.fun's
`diff-speed-01-run-20261126` bounty. It preserves the reference implementation's
line interning, Myers traversal, tie-breaking, hunks, and exact output format.

The native addon reads `cases.json` directly, parses and interns both texts in
C, derives a candidate edit path from long unique-line anchors, and searches a
narrow band around that path. If the narrow search cannot reach the end, it
falls back to the full exact Myers search. It writes `answers.json` itself and
exits immediately after a successful run. The JavaScript layer retains an exact
WASM fallback for direct calls to `solve.js`.

## Run

```sh
MAKEFUN_INPUT_DIR=/input MAKEFUN_OUTPUT_DIR=/output node main.ts
```

The program reads `cases.json` from the input directory and writes `answers.json`
to the output directory.

## Verification

The practice output matches the house baseline byte for byte. The native fast
path and full exact path were also checked against the reference WASM core over
400 generated cases covering CRLF, missing final newlines, repeated lines, moved
blocks, swaps, and Myers tie-break cases.

## Build

`diff.node` is built for the Linux x86-64 Node 22 runtime used by the grader:

```sh
zig cc -target x86_64-linux-gnu -O3 -mavx2 -msse4.2 -fPIC -shared \
  -I node_headers/include/node \
  full-native.c \
  -o diff.node -Wl,--strip-all
```

The source uses only the Node-API C interface. `core.wasm` is the exact fallback
used if the platform addon cannot be loaded.
