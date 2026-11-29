import { execFileSync } from 'node:child_process';
import {
  copyFileSync,
  mkdirSync,
  readFileSync,
  rmSync,
  statSync,
  writeFileSync,
} from 'node:fs';

const [kitDir, workspace, startText, countText] = process.argv.slice(2);
if (!kitDir || !workspace || !startText || !countText) {
  throw new Error(
    'usage: node sweep-safety.mjs <kitDir> <workspace> <startSeed> <count>',
  );
}

const start = Number(startText);
const count = Number(countText);
const genIn = '/tmp/safety-gen-input';
const genOut = '/tmp/safety-gen-output';
const inputFile = '/input/cases.json';
const outputFile = '/output/answers.json';

function run(command, args, options = {}) {
  return execFileSync(command, args, {
    cwd: workspace,
    encoding: 'utf8',
    stdio: ['ignore', 'pipe', 'pipe'],
    ...options,
  });
}

function answers(path) {
  return JSON.parse(readFileSync(path, 'utf8'));
}

function firstHeader(value) {
  return value.slice(0, value.indexOf('\n'));
}

function describeMismatch(want, got) {
  const at = want.findIndex((entry, index) => entry !== got[index]);
  if (at < 0) return 'case-count';
  return `case=${at} want=${firstHeader(want[at])} got=${firstHeader(got[at])}`;
}

let levietFailures = 0;
let adhityaFailures = 0;
for (let seed = start; seed < start + count; seed++) {
  rmSync(genIn, { recursive: true, force: true });
  rmSync(genOut, { recursive: true, force: true });
  mkdirSync(genIn, { recursive: true });
  writeFileSync(
    `${genIn}/seed.json`,
    `{"schema":"agent-fun/instance-seed/v1","seed":"${seed
      .toString(16)
      .padStart(64, '0')}"}\n`,
  );
  run(process.execPath, [`${kitDir}/program/generator/draw.ts`], {
    env: {
      ...process.env,
      MAKEFUN_INPUT_DIR: genIn,
      MAKEFUN_OUTPUT_DIR: genOut,
    },
  });
  copyFileSync(`${genOut}/input/cases.json`, inputFile);
  const expected = JSON.parse(
    readFileSync(`${genOut}/reference/expected.json`, 'utf8'),
  ).cases.map((entry) => entry.output);

  rmSync(outputFile, { force: true });
  run(process.execPath, [`${workspace}/d.node`]);
  const leviet = answers(outputFile);
  rmSync(outputFile, { force: true });
  run(process.execPath, [`${workspace}/adhitya.node`]);
  const adhitya = answers(outputFile);

  const levietOk = JSON.stringify(leviet) === JSON.stringify(expected);
  const adhityaOk = JSON.stringify(adhitya) === JSON.stringify(expected);
  if (!levietOk) levietFailures++;
  if (!adhityaOk) adhityaFailures++;
  console.log(
    JSON.stringify({
      seed,
      casesBytes: statSync(inputFile).size,
      leviet: levietOk ? 'ok' : describeMismatch(expected, leviet),
      adhitya: adhityaOk ? 'ok' : describeMismatch(expected, adhitya),
    }),
  );
}

console.log(
  JSON.stringify({
    seeds: count,
    levietFailures,
    adhityaFailures,
  }),
);
