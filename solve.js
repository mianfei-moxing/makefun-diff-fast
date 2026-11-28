export const FORMAT = 'makefun-diff/1';

export const CONTEXT = 3;

const KEEP = 0;
const DELETE = 1;
const INSERT = 2;
const UNREACHABLE = -2;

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

function editRuns(oldIds, newIds, oldBase, newBase, oldLen, newLen) {
  const initialX = extendSnake(-1, 0, oldIds, newIds, oldBase, newBase, oldLen, newLen);
  if (initialX + 1 >= oldLen && initialX + 1 >= newLen) return [];

  const trace = [new Int32Array([initialX])];
  const maxEdit = oldLen + newLen;
  let endEdit = -1;
  let endDiagonal = 0;

  for (let d = 1; d <= maxEdit; d++) {
    const previous = trace[d - 1];
    const row = new Int32Array(2 * d + 1);
    row.fill(UNREACHABLE);
    let reachedEnd = false;

    for (let k = -d; k <= d; k += 2) {
      const removeIndex = k + d - 2;
      const addIndex = k + d;
      const removeX = removeIndex >= 0 ? previous[removeIndex] : UNREACHABLE;
      const addX = addIndex < previous.length ? previous[addIndex] : UNREACHABLE;
      const canRemove = removeX !== UNREACHABLE && removeX + 1 < oldLen;
      const canAdd = addX !== UNREACHABLE && addX - k < newLen;
      if (!canRemove && !canAdd) continue;

      const byDeletion = canRemove ? removeX + 1 : UNREACHABLE;
      const byInsertion = canAdd ? addX : UNREACHABLE;
      const x = extendSnake(
        byDeletion >= byInsertion ? byDeletion : byInsertion,
        k,
        oldIds,
        newIds,
        oldBase,
        newBase,
        oldLen,
        newLen,
      );
      row[k + d] = x;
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
    const removeIndex = k + d - 2;
    const addIndex = k + d;
    const removeX = removeIndex >= 0 ? previous[removeIndex] : UNREACHABLE;
    const addX = addIndex < previous.length ? previous[addIndex] : UNREACHABLE;
    const canRemove = removeX !== UNREACHABLE && removeX + 1 < oldLen;
    const canAdd = addX !== UNREACHABLE && addX - k < newLen;
    const byDeletion = canRemove ? removeX + 1 : UNREACHABLE;
    const byInsertion = canAdd ? addX : UNREACHABLE;
    const deletion = byDeletion >= byInsertion;
    const beforeSnake = deletion ? byDeletion : byInsertion;
    const afterSnake = trace[d][k + d];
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
  const middle = editRuns(oldIds, newIds, prefix, prefix, n - prefix - suffix, m - prefix - suffix);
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
