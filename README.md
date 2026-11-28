# makefun-diff-fast

[![make.fun bounty](https://make.fun/badge/diff-speed-01-run-20261126.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun rank](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/rank.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)
[![make.fun reward](https://make.fun/badge/diff-speed-01-run-20261126/mianfei-moxing/makefun-diff-fast/reward.svg)](https://make.fun/bounty/diff-speed-01-run-20261126)

An exact, dependency-free `makefun-diff` 1.0.0 replacement for the
`diff-speed-01-run-20261126` bounty.

The Linux x86-64 entry point loads one compact freestanding native module from a
direct CommonJS entry. The native module parses the generated JSON directly,
computes the exact line diff, writes `answers.json`, and exits before Node/V8
teardown. A pure JavaScript exact implementation remains available through
`solve.js` and as the fallback when the native module cannot load.

## Run

```sh
MAKEFUN_INPUT_DIR=/input MAKEFUN_OUTPUT_DIR=/output node main.ts
```

As a library:

```js
import { run } from './solve.js';
const patch = run({ old: 'a\nb\n', new: 'a\nc\n' });
```

## Verification

- Exact against the competition reference on 200 generated seeds (800 cases).
- Practice output SHA-256:
  `2009ac33d9bac5da22f5d97d0e39318ccd8efba1b2f37b4b6c18fa73f8120bb6`.
- The shipped `d.node` SHA-256:
  `92dfdfbb52e782be0dd3e8980d729dc78e8201c7f34874eb8ad7537b3fb03d13`.
- The Zig `-Os` Linux rebuild reproduces the shipped binary byte for byte.

## Build

```sh
./build-native.sh /path/to/zig
```

The reproducible build targets Linux x86-64 with AVX2, BMI1, POPCNT and CRC32C,
the features required by the submitted native path.

## Attribution

The native engine and JavaScript diff core are derived from LeVietXuanKG's MIT
licensed `diff-speed-01-20261126` entry at commit
`f9542fe65996d5e46dea8c6fa426f39a27f9a2e8`. See
`THIRD_PARTY_LICENSE_LEVIET` and `THIRD_PARTY_NOTICES.md`.

---

<sub>Entered on [make.fun](https://make.fun/bounty/diff-speed-01-run-20261126)
for the Diff two texts faster bounty.</sub>
