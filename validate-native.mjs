import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { pathToFileURL } from 'node:url';

const reference = process.argv[2];
const candidate = process.argv[3];
const seedCount = Number(process.argv[4] ?? 100);
const kit = process.env.KIT_DIR;
if (!reference || !candidate || !kit) {
  throw new Error('usage: node validate-native.mjs <reference.node> <candidate.node> [seeds]');
}

const { generate } = await import(
  pathToFileURL(join(kit, 'program/generator/subject/diff-pairs.mjs')).href
);
const { streamFor } = await import(
  pathToFileURL(join(kit, 'program/generator/rng.ts')).href
);

const root = mkdtempSync(join(tmpdir(), 'makefun-native-validate-'));
const inputDir = join(root, 'input');
const referenceDir = join(root, 'reference');
const candidateDir = join(root, 'candidate');
mkdirSync(inputDir);
mkdirSync(referenceDir);
mkdirSync(candidateDir);

let passed = 0;
for (let seedIndex = 1; seedIndex <= seedCount; seedIndex++) {
  const seed = seedIndex.toString(16).padStart(64, '0');
  const cases = Array.from({ length: 4 }, (_, caseIndex) => ({
    id: `g-${String(caseIndex + 1).padStart(4, '0')}`,
    input: generate(streamFor(seed, 'case', caseIndex), caseIndex),
  }));
  writeFileSync(join(inputDir, 'cases.json'), JSON.stringify(cases));

  for (const [name, module, outputDir] of [
    ['reference', reference, referenceDir],
    ['candidate', candidate, candidateDir],
  ]) {
    const run = spawnSync(process.execPath, [module], {
      env: {
        ...process.env,
        MAKEFUN_INPUT_DIR: inputDir,
        MAKEFUN_OUTPUT_DIR: outputDir,
      },
      stdio: 'inherit',
    });
    if (run.status !== 0) throw new Error(`${name} failed on seed ${seedIndex}`);
  }

  const wanted = readFileSync(join(referenceDir, 'answers.json'));
  const actual = readFileSync(join(candidateDir, 'answers.json'));
  if (wanted.equals(actual)) {
    passed++;
  } else {
    console.log(`FAIL seed ${seedIndex}: ${actual.length} bytes, expected ${wanted.length}`);
  }
  if (seedIndex % 10 === 0) console.log(`seeds ${seedIndex}/${seedCount}: ${passed}/${seedIndex}`);
}

rmSync(root, { recursive: true, force: true });
console.log(`PASS ${passed}/${seedCount}`);
if (passed !== seedCount) process.exitCode = 1;
