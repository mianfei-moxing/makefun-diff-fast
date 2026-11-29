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
  const wantBodyAt = want.indexOf('\n') + 1;
  const gotBodyAt = got.indexOf('\n') + 1;
  let bodyAt = 0;
  while (
    wantBodyAt + bodyAt < want.length &&
    gotBodyAt + bodyAt < got.length &&
    want.charCodeAt(wantBodyAt + bodyAt) === got.charCodeAt(gotBodyAt + bodyAt)
  ) {
    bodyAt++;
  }
  const wantLines = want.split('\n');
  const gotLines = got.split('\n');
  let lineAt = 0;
  while (
    lineAt < wantLines.length &&
    lineAt < gotLines.length &&
    wantLines[lineAt] === gotLines[lineAt]
  ) {
    lineAt++;
  }
  console.log(`first body difference at offset ${bodyAt}, output line ${lineAt + 1}`);
  console.log(`expected body near ${JSON.stringify(want.slice(Math.max(wantBodyAt, wantBodyAt + bodyAt - 240), wantBodyAt + bodyAt + 480))}`);
  console.log(`actual body near   ${JSON.stringify(got.slice(Math.max(gotBodyAt, gotBodyAt + bodyAt - 240), gotBodyAt + bodyAt + 480))}`);
  console.log(`expected lines near ${JSON.stringify(wantLines.slice(Math.max(0, lineAt - 4), lineAt + 8))}`);
  console.log(`actual lines near   ${JSON.stringify(gotLines.slice(Math.max(0, lineAt - 4), lineAt + 8))}`);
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
