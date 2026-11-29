import { readFileSync } from 'node:fs';

const expectedPath = process.argv[2];
const actualPath = process.argv[3];
if (!expectedPath || !actualPath) {
  throw new Error('usage: node diagnose-4091.mjs <expected.json> <answers.json>');
}

const expected = JSON.parse(readFileSync(expectedPath, 'utf8')).cases.map(
  (entry) => entry.output,
);
const actual = JSON.parse(readFileSync(actualPath, 'utf8'));
if (actual.length !== expected.length) {
  throw new Error(`answer count ${actual.length}, expected ${expected.length}`);
}

let mismatches = 0;
for (let caseIndex = 0; caseIndex < expected.length; caseIndex++) {
  const want = expected[caseIndex];
  const got = actual[caseIndex];
  if (want === got) continue;
  mismatches++;

  let at = 0;
  while (at < want.length && at < got.length && want.charCodeAt(at) === got.charCodeAt(at)) {
    at++;
  }
  let wantEnd = want.length;
  let gotEnd = got.length;
  while (
    wantEnd > at &&
    gotEnd > at &&
    want.charCodeAt(wantEnd - 1) === got.charCodeAt(gotEnd - 1)
  ) {
    wantEnd--;
    gotEnd--;
  }

  console.log(`case ${caseIndex}: differs at UTF-16 offset ${at}`);
  console.log(`expected bytes ${Buffer.byteLength(want)}, actual bytes ${Buffer.byteLength(got)}`);
  console.log(`expected header ${JSON.stringify(want.slice(0, want.indexOf('\n')))}`);
  console.log(`actual header   ${JSON.stringify(got.slice(0, got.indexOf('\n')))}`);
  console.log(`expected near ${JSON.stringify(want.slice(Math.max(0, at - 120), at + 240))}`);
  console.log(`actual near   ${JSON.stringify(got.slice(Math.max(0, at - 120), at + 240))}`);
  console.log(
    `expected line ${want.slice(0, at).split('\n').length}, actual line ${
      got.slice(0, at).split('\n').length
    }`,
  );
}

if (mismatches > 0) {
  throw new Error(`${mismatches} case(s) differ`);
}
console.log('all cases identical');
