# makefun-diff-fast

[![make.fun bounty](https://make.fun/badge/diff-speed-01-run-20261126.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun rank](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/rank.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun reward](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/reward.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)

A faster drop-in implementation of `makefun-diff` 1.0.0 for make.fun's
`diff-speed-01-run-20261126` bounty. It preserves the reference implementation's
line interning, Myers traversal, tie-breaking, hunks, and exact output format.

The main speedups are typed-array trace rows and avoiding the reference
implementation's repeated trace-object copies.

## Run

```sh
MAKEFUN_INPUT_DIR=/input MAKEFUN_OUTPUT_DIR=/output node main.ts
```

The program reads `cases.json` from the input directory and writes `answers.json`
to the output directory.

## Verification

The practice output matches the house baseline byte for byte. The implementation
was also checked against the baseline over 20,000 generated cases covering empty
text, CRLF, missing final newlines, repeated lines, and Myers tie-break cases.
