import { Buffer } from 'node:buffer';
import { readFileSync } from 'node:fs';
import { createRequire } from 'node:module';

export const FORMAT = 'makefun-diff/1';

export const CONTEXT = 3;

const KEEP = 0;
const DELETE = 1;
const INSERT = 2;
const UNREACHABLE = -2;

const WASM_BASE64 =
  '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';

let wasm = null;
let OLD_PTR = 0;
let NEW_PTR = 0;
let RUNS_PTR = 0;
let native = null;
let nativePatch = null;
let nativePatchFast = null;
try {
  const addon = createRequire(import.meta.url)('./diff.node');
  if (process.env.MAKEFUN_DIFF_NO_NATIVE !== '1' && typeof addon.diffPatchFast === 'function') {
    nativePatchFast = addon.diffPatchFast;
  }
  if (process.env.MAKEFUN_DIFF_NO_NATIVE !== '1' && typeof addon.diffPatch === 'function') {
    nativePatch = addon.diffPatch;
  }
  if (typeof addon.diff === 'function') native = addon;
} catch {
  // Linux builds use the native core; elsewhere the WASM core is exact too.
}
try {
  if (nativePatch === null) {
    const module = new WebAssembly.Module(readFileSync(new URL('./core.wasm', import.meta.url)));
    wasm = new WebAssembly.Instance(module, {}).exports;
    OLD_PTR = wasm.__heap_base.value;
    NEW_PTR = OLD_PTR + 262144;
    RUNS_PTR = NEW_PTR + 262144;
  }
} catch {
  // The exact JavaScript search below is the fallback on a runtime without WebAssembly.
}

function internLines(text, ids, lineIds, lines) {
  let start = 0;
  for (;;) {
    const end = text.indexOf('\n', start);
    if (end === -1) break;
    const line = text.slice(start, end + 1);
    let id = lineIds.get(line);
    if (id === undefined) {
      id = lines.length;
      lineIds.set(line, id);
      lines.push(line);
    }
    ids.push(id);
    start = end + 1;
  }
  if (start < text.length) {
    const line = text.slice(start);
    let id = lineIds.get(line);
    if (id === undefined) {
      id = lines.length;
      lineIds.set(line, id);
      lines.push(line);
    }
    ids.push(id);
  }
}

function extendSnake(x, k, oldIds, newIds, oldBase, newBase, oldLen, newLen) {
  let y = x - k;
  while (x + 1 < oldLen && y + 1 < newLen && oldIds[oldBase + x + 1] === newIds[newBase + y + 1]) {
    x++;
    y++;
  }
  return x;
}

function wasmEditRuns(oldIds, newIds, oldBase, newBase, oldLen, newLen) {
  if (wasm === null || oldLen === 0 || newLen === 0) return null;
  const memory = wasm.memory;
  new Int32Array(memory.buffer, OLD_PTR, oldLen).set(oldIds.slice(oldBase, oldBase + oldLen));
  new Int32Array(memory.buffer, NEW_PTR, newLen).set(newIds.slice(newBase, newBase + newLen));
  const count = wasm.diff(
    OLD_PTR,
    NEW_PTR,
    oldLen,
    newLen,
    RUNS_PTR,
  );
  if (count < 0) return null;
  const encoded = new Int32Array(memory.buffer, RUNS_PTR, count * 2);
  const runs = [];
  for (let i = 0; i < encoded.length; i += 2) {
    const kind = encoded[i];
    const amount = encoded[i + 1];
    const last = runs.length === 0 ? undefined : runs[runs.length - 1];
    if (last !== undefined && last.kind === kind) last.count += amount;
    else runs.push({ kind, count: amount });
  }
  return runs;
}

function nativeEditRuns(oldIds, newIds, oldBase, newBase, oldLen, newLen) {
  if (native === null || oldLen === 0 || newLen === 0) return null;
  const encoded = native.diff(
    new Int32Array(oldIds.slice(oldBase, oldBase + oldLen)),
    new Int32Array(newIds.slice(newBase, newBase + newLen)),
  );
  const runs = [];
  for (let i = 0; i < encoded.length; i += 2) {
    const kind = encoded[i];
    const amount = encoded[i + 1];
    const last = runs.length === 0 ? undefined : runs[runs.length - 1];
    if (last !== undefined && last.kind === kind) last.count += amount;
    else runs.push({ kind, count: amount });
  }
  return runs;
}

function editRuns(oldIds, newIds, oldBase, newBase, oldLen, newLen) {
  const initialX = extendSnake(-1, 0, oldIds, newIds, oldBase, newBase, oldLen, newLen);
  if (initialX + 1 >= oldLen && initialX + 1 >= newLen) return [];

  // Row d holds only the d + 1 reachable diagonals, indexed by (k + d) / 2.
  // The full 2 * d + 1 layout doubled both the work and the trace's memory.
  const trace = [new Int32Array([initialX])];
  const maxEdit = oldLen + newLen;
  let endEdit = -1;
  let endDiagonal = 0;

  for (let d = 1; d <= maxEdit; d++) {
    const previous = trace[d - 1];
    const row = new Int32Array(d + 1);
    let reachedEnd = false;

    for (let index = 0; index <= d; index++) {
      const k = 2 * index - d;
      const removeX = index > 0 ? previous[index - 1] : UNREACHABLE;
      const addX = index < d ? previous[index] : UNREACHABLE;
      const canRemove = removeX !== UNREACHABLE && removeX + 1 < oldLen;
      const canAdd = addX !== UNREACHABLE && addX - k < newLen;
      if (!canRemove && !canAdd) {
        row[index] = UNREACHABLE;
        continue;
      }

      const byDeletion = canRemove ? removeX + 1 : UNREACHABLE;
      const byInsertion = canAdd ? addX : UNREACHABLE;
      let x = byDeletion >= byInsertion ? byDeletion : byInsertion;
      let y = x - k;
      const oldAt = oldBase + x + 1;
      const newAt = newBase + y + 1;
      if (oldAt < oldBase + oldLen && newAt < newBase + newLen && oldIds[oldAt] === newIds[newAt]) {
        do {
          x++;
          y++;
        } while (
          oldBase + x + 1 < oldBase + oldLen &&
          newBase + y + 1 < newBase + newLen &&
          oldIds[oldBase + x + 1] === newIds[newBase + y + 1]
        );
      }
      row[index] = x;
      if (x + 1 >= oldLen && x - k + 1 >= newLen) {
        endEdit = d;
        endDiagonal = k;
        reachedEnd = true;
        break;
      }
    }

    trace.push(row);
    if (reachedEnd) break;
  }

  const reversed = [];
  let d = endEdit;
  let k = endDiagonal;
  while (d > 0) {
    const previous = trace[d - 1];
    const index = (k + d) >>> 1;
    const removeX = index > 0 ? previous[index - 1] : UNREACHABLE;
    const addX = index < d ? previous[index] : UNREACHABLE;
    const canRemove = removeX !== UNREACHABLE && removeX + 1 < oldLen;
    const canAdd = addX !== UNREACHABLE && addX - k < newLen;
    const byDeletion = canRemove ? removeX + 1 : UNREACHABLE;
    const byInsertion = canAdd ? addX : UNREACHABLE;
    const deletion = byDeletion >= byInsertion;
    const beforeSnake = deletion ? byDeletion : byInsertion;
    const afterSnake = trace[d][index];
    const common = afterSnake - beforeSnake;
    if (common > 0) reversed.push(KEEP, common);
    reversed.push(deletion ? DELETE : INSERT, 1);
    k = deletion ? k - 1 : k + 1;
    d--;
  }

  const initialCommon = trace[0][0] + 1;
  if (initialCommon > 0) reversed.push(KEEP, initialCommon);

  const runs = [];
  for (let i = reversed.length - 2; i >= 0; i -= 2) {
    const kind = reversed[i];
    const count = reversed[i + 1];
    const last = runs.length === 0 ? undefined : runs[runs.length - 1];
    if (last !== undefined && last.kind === kind) last.count += count;
    else runs.push({ kind, count });
  }
  return runs;
}

function written(op, line) {
  return line.charCodeAt(line.length - 1) === 10 ? `${op}${line}` : `${op}${line}\n%\n`;
}

export function diffPatch(input) {
  if (input === null || typeof input !== 'object' || typeof input.old !== 'string' || typeof input.new !== 'string') {
    throw new TypeError('makefun-diff: the input is { old, new }, two strings');
  }
  if (nativePatchFast !== null) {
    try {
      return nativePatchFast(input.old, input.new);
    } catch {
      // Fall through to the exact native or WASM implementation.
    }
  }
  if (nativePatch !== null) {
    try {
      return nativePatch(input.old, input.new);
    } catch {
      // Keep the pure JS/WASM path as a safety net if the addon cannot load.
    }
  }

  const lineIds = new Map();
  const lines = [];
  const oldIds = [];
  const newIds = [];
  internLines(input.old, oldIds, lineIds, lines);
  internLines(input.new, newIds, lineIds, lines);

  const n = oldIds.length;
  const m = newIds.length;
  let prefix = 0;
  while (prefix < n && prefix < m && oldIds[prefix] === newIds[prefix]) prefix++;
  let suffix = 0;
  while (
    suffix < n - prefix &&
    suffix < m - prefix &&
    oldIds[n - 1 - suffix] === newIds[m - 1 - suffix]
  ) {
    suffix++;
  }

  const runs = [];
  if (prefix > 0) runs.push({ kind: KEEP, count: prefix });
  const middle =
    nativeEditRuns(oldIds, newIds, prefix, prefix, n - prefix - suffix, m - prefix - suffix) ??
    wasmEditRuns(oldIds, newIds, prefix, prefix, n - prefix - suffix, m - prefix - suffix) ??
    editRuns(oldIds, newIds, prefix, prefix, n - prefix - suffix, m - prefix - suffix);
  for (let i = 0; i < middle.length; i++) runs.push(middle[i]);
  if (suffix > 0) runs.push({ kind: KEEP, count: suffix });

  const changes = [];
  let oldPos = 0;
  let newPos = 0;
  let deleted = 0;
  let inserted = 0;
  for (let i = 0; i < runs.length; i++) {
    const run = runs[i];
    if (run.kind === KEEP) {
      oldPos += run.count;
      newPos += run.count;
      continue;
    }
    let change = changes.length === 0 ? undefined : changes[changes.length - 1];
    if (
      change === undefined ||
      change.oldPos + change.deleted !== oldPos ||
      change.newPos + change.inserted !== newPos
    ) {
      change = { oldPos, newPos, deleted: 0, inserted: 0 };
      changes.push(change);
    }
    if (run.kind === DELETE) {
      change.deleted += run.count;
      oldPos += run.count;
      deleted += run.count;
    } else {
      change.inserted += run.count;
      newPos += run.count;
      inserted += run.count;
    }
  }

  const hunks = [];
  for (let i = 0; i < changes.length; i++) {
    const change = changes[i];
    const hunk = hunks.length === 0 ? undefined : hunks[hunks.length - 1];
    const previous = hunk === undefined ? undefined : hunk[hunk.length - 1];
    if (previous !== undefined && change.oldPos - (previous.oldPos + previous.deleted) <= 2 * CONTEXT) {
      hunk.push(change);
    } else {
      hunks.push([change]);
    }
  }

  const output = [`${FORMAT} old=${n} new=${m} hunks=${hunks.length} deleted=${deleted} inserted=${inserted}\n`];
  for (let h = 0; h < hunks.length; h++) {
    const hunk = hunks[h];
    const first = hunk[0];
    const last = hunk[hunk.length - 1];
    const oldStart = Math.max(0, first.oldPos - CONTEXT);
    const newStart = first.newPos - (first.oldPos - oldStart);
    const after = Math.min(CONTEXT, n - (last.oldPos + last.deleted));
    const oldEnd = last.oldPos + last.deleted + after;
    const newEnd = last.newPos + last.inserted + after;
    output.push(`@ ${oldStart + 1} ${oldEnd - oldStart} ${newStart + 1} ${newEnd - newStart}\n`);

    let at = oldStart;
    for (let i = 0; i < hunk.length; i++) {
      const change = hunk[i];
      for (; at < change.oldPos; at++) output.push(written('=', lines[oldIds[at]]));
      for (let j = 0; j < change.deleted; j++) {
        output.push(written('-', lines[oldIds[change.oldPos + j]]));
      }
      for (let j = 0; j < change.inserted; j++) {
        output.push(written('+', lines[newIds[change.newPos + j]]));
      }
      at = change.oldPos + change.deleted;
    }
    for (; at < oldEnd; at++) output.push(written('=', lines[oldIds[at]]));
  }
  return output.join('');
}

export function run(input) {
  return diffPatch(input);
}
