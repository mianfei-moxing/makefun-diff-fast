#include <node_api.h>
#include <immintrin.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define UNREACHABLE (-2)
#define KEEP 0
#define OP_DELETE 1
#define INSERT 2
#define CONTEXT 3

#ifndef ANCHOR_MIN
#define ANCHOR_MIN 14
#endif

#ifndef ANCHOR_TRIM
#define ANCHOR_TRIM 0
#endif

#ifndef BAND_RADIUS
#define BAND_RADIUS 4
#endif

#define BAND_STATES (2 * BAND_RADIUS + 1)

typedef struct {
  uint32_t start;
  uint32_t len;
  uint32_t hash;
  uint32_t has_newline;
} line_span;

typedef struct {
  char *text;
  size_t text_len;
  line_span *lines;
  int32_t line_count;
  int32_t *ids;
} text_view;

typedef struct {
  struct {
    uint32_t id;
    uint32_t hash;
  } *slots;
  uint32_t *rep_start;
  uint32_t *rep_len;
  const char **rep_data;
  uint32_t cap;
  uint32_t used;
  uint32_t limit;
} intern_table;

#ifdef PROFILE
static uint64_t intern_probes = 0;
static uint64_t intern_compares = 0;
#endif

typedef struct {
  int32_t *v;
  uint16_t *trace;
  int32_t *reverse_kind;
  int32_t *reverse_count;
  int32_t *runs;
  size_t trace_cap;
  size_t reverse_cap;
  size_t run_cap;
} workspace;

typedef struct {
  int32_t old_pos;
  int32_t new_pos;
  int32_t deleted;
  int32_t inserted;
} change;

typedef struct {
  int32_t old_pos;
  int32_t new_pos;
  int32_t len;
} anchor_span;

typedef struct {
  char *data;
  size_t len;
  size_t cap;
} output_buffer;

static FILE *open_path(const char *path, const char *mode) {
#ifdef _WIN32
  wchar_t wide_path[4096];
  wchar_t wide_mode[8];
  const int length = MultiByteToWideChar(
      CP_UTF8, 0, path, -1, wide_path, (int)(sizeof(wide_path) / sizeof(wide_path[0])));
  const int mode_length = MultiByteToWideChar(
      CP_UTF8,
      0,
      mode,
      -1,
      wide_mode,
      (int)(sizeof(wide_mode) / sizeof(wide_mode[0])));
  if (length <= 0 || mode_length <= 0) return NULL;
  return _wfopen(wide_path, wide_mode);
#else
  return fopen(path, mode);
#endif
}

static void free_text(text_view *view) {
  free(view->text);
  free(view->lines);
  free(view->ids);
  memset(view, 0, sizeof(*view));
}

static int allocate_power_of_two(uint32_t wanted, uint32_t *out) {
  uint32_t value = 8;
  while (value < wanted) {
    if (value > UINT32_MAX / 2u) return 0;
    value *= 2u;
  }
  *out = value;
  return 1;
}

static int intern_init(intern_table *table, uint32_t line_limit) {
  uint32_t wanted;
  wanted = line_limit;
  if (!allocate_power_of_two(wanted, &table->cap)) return 0;
  table->slots = calloc((size_t)table->cap, sizeof(*table->slots));
  table->rep_start = (uint32_t *)malloc((size_t)line_limit * sizeof(uint32_t));
  table->rep_len = (uint32_t *)malloc((size_t)line_limit * sizeof(uint32_t));
  table->rep_data = (const char **)malloc((size_t)line_limit * sizeof(char *));
  if (table->slots == NULL || table->rep_start == NULL ||
      table->rep_len == NULL || table->rep_data == NULL) {
    free(table->slots);
    free(table->rep_start);
    free(table->rep_len);
    free(table->rep_data);
    memset(table, 0, sizeof(*table));
    return 0;
  }
  table->limit = line_limit;
  return 1;
}

static void intern_free(intern_table *table) {
  free(table->slots);
  free(table->rep_start);
  free(table->rep_len);
  free(table->rep_data);
  memset(table, 0, sizeof(*table));
}

static inline int32_t span_equal(const char *a, const char *b, uint32_t len) {
  return len == 0 || memcmp(a, b, (size_t)len) == 0;
}

static int32_t intern_line(
    intern_table *table,
    const char *source,
    uint32_t start,
    uint32_t len,
    uint32_t hash) {
  uint32_t mask = table->cap - 1u;
  uint32_t slot = hash & mask;
  const char *value = source + start;
  for (;;) {
#ifdef PROFILE
    intern_probes++;
#endif
    uint32_t stored = table->slots[slot].id;
    if (stored == 0) {
      uint32_t id = table->used++;
      if (id >= table->limit) return -1;
      table->rep_start[id] = start;
      table->rep_len[id] = len;
      table->rep_data[id] = source;
      table->slots[slot].id = id + 1u;
      table->slots[slot].hash = hash;
      return (int32_t)id;
    }
    uint32_t id = stored - 1u;
    if (table->slots[slot].hash == hash && table->rep_len[id] == len) {
#ifdef PROFILE
      intern_compares++;
#endif
      if (span_equal(table->rep_data[id] + table->rep_start[id], value, len)) {
        return (int32_t)id;
      }
    }
    slot = (slot + 1u) & mask;
  }
}

static uint32_t hash_span(const char *value, uint32_t len) {
  uint32_t hash = 0x9e3779b9u ^ len;
  while (len >= 8u) {
    uint64_t word;
    memcpy(&word, value, sizeof(word));
    hash = (uint32_t)_mm_crc32_u64(hash, word);
    value += 8u;
    len -= 8u;
  }
  uint64_t tail = 0;
  if (len > 0) memcpy(&tail, value, len);
  hash = (uint32_t)_mm_crc32_u64(hash, tail);
  hash ^= hash >> 16;
  return hash;
}

static int index_text(text_view *view, size_t copied) {
  const char *text = view->text;
  uint32_t count = 0;
  for (size_t i = 0; i < copied; i++) if (text[i] == '\n') count++;
  if (copied > 0 && text[copied - 1] != '\n') count++;
  if (count > INT32_MAX) {
    return 0;
  }

  line_span *lines = (line_span *)malloc((size_t)count * sizeof(line_span));
  int32_t *ids = (int32_t *)malloc((size_t)count * sizeof(int32_t));
  if ((count > 0 && lines == NULL) || (count > 0 && ids == NULL)) {
    free(lines);
    free(ids);
    return 0;
  }

  uint32_t line = 0;
  uint32_t start = 0;
  for (size_t i = 0; i < copied; i++) {
    if (text[i] != '\n') continue;
    uint32_t len = (uint32_t)(i - start + 1u);
    lines[line].start = start;
    lines[line].len = len;
    lines[line].has_newline = 1;
    line++;
    start = (uint32_t)i + 1u;
  }
  if (start < copied) {
    uint32_t len = (uint32_t)(copied - start);
    lines[line].start = start;
    lines[line].len = len;
    lines[line].has_newline = 0;
    line++;
  }
  if (line != count) {
    free(lines);
    free(ids);
    return 0;
  }

  view->text_len = copied;
  view->lines = lines;
  view->line_count = (int32_t)count;
  view->ids = ids;
  return 1;
}

static int read_text(napi_env env, napi_value value, text_view *view) {
  size_t text_len = 0;
  if (napi_get_value_string_latin1(env, value, NULL, 0, &text_len) != napi_ok ||
      text_len > UINT32_MAX) {
    return 0;
  }
  char *text = (char *)malloc(text_len + 1u);
  if (text == NULL) return 0;
  size_t copied = 0;
  if (napi_get_value_string_latin1(
          env, value, text, text_len + 1u, &copied) != napi_ok) {
    free(text);
    return 0;
  }
  text[copied] = 0;
  view->text = text;
  if (!index_text(view, copied)) {
    free_text(view);
    return 0;
  }
  return 1;
}

static inline uint32_t json_special_mask(const char *text) {
  const __m256i chunk =
      _mm256_loadu_si256((const __m256i *)(const void *)text);
  const __m256i quotes =
      _mm256_cmpeq_epi8(chunk, _mm256_set1_epi8('"'));
  const __m256i slashes =
      _mm256_cmpeq_epi8(chunk, _mm256_set1_epi8('\\'));
  return (uint32_t)_mm256_movemask_epi8(_mm256_or_si256(quotes, slashes));
}

static int index_json_text(
    char *source,
    size_t source_len,
    text_view *view,
    const char **after) {
  size_t capacity = 64u;
  line_span *lines = (line_span *)malloc(capacity * sizeof(line_span));
  if (lines == NULL) return 0;

  size_t count = 0;
  size_t line_start = 0;
  size_t at = 0;
  for (;;) {
    while (at + 32u <= source_len) {
      const uint32_t special = json_special_mask(source + at);
      if (special != 0) {
        at += (size_t)__builtin_ctz(special);
        break;
      }
      at += 32u;
    }
    if (at >= source_len) break;
    const char value = source[at];
    if (value == '"') {
      break;
    }
    if (value == '\\') {
      if (at + 1u >= source_len) {
        free(lines);
        return 0;
      }
      const char escaped = source[at + 1u];
      const size_t width = escaped == 'u' ? 6u : 2u;
      if (at + width > source_len) {
        free(lines);
        return 0;
      }
      if (escaped == 'n') {
        if (count == capacity) {
          if (capacity > SIZE_MAX / 2u / sizeof(line_span)) {
            free(lines);
            return 0;
          }
          capacity *= 2u;
          line_span *grown =
              (line_span *)realloc(lines, capacity * sizeof(line_span));
          if (grown == NULL) {
            free(lines);
            return 0;
          }
          lines = grown;
        }
        const size_t length = at + width - line_start;
        if (length > UINT32_MAX) {
          free(lines);
          return 0;
        }
        line_span *line = &lines[count++];
        line->start = (uint32_t)line_start;
        line->len = (uint32_t)length;
        line->has_newline = 1;
        line->hash = hash_span(source + line_start, (uint32_t)length);
        line_start = at + width;
      }
      at += width;
      continue;
    }
    at++;
  }
  if (at >= source_len || source[at] != '"') {
    free(lines);
    return 0;
  }
  if (line_start < at) {
    if (count == capacity) {
      if (capacity > SIZE_MAX / 2u / sizeof(line_span)) {
        free(lines);
        return 0;
      }
      capacity *= 2u;
      line_span *grown =
          (line_span *)realloc(lines, capacity * sizeof(line_span));
      if (grown == NULL) {
        free(lines);
        return 0;
      }
      lines = grown;
    }
    const size_t length = at - line_start;
    if (length > UINT32_MAX) {
      free(lines);
      return 0;
    }
    line_span *line = &lines[count];
    line->start = (uint32_t)line_start;
    line->len = (uint32_t)length;
    line->has_newline = 0;
    line->hash = hash_span(source + line_start, (uint32_t)length);
    count++;
  }
  if (count > INT32_MAX) {
    free(lines);
    return 0;
  }
  int32_t *ids = count == 0
      ? NULL
      : (int32_t *)malloc(count * sizeof(int32_t));
  if (count > 0 && ids == NULL) {
    free(lines);
    return 0;
  }
  view->text = source;
  view->text_len = at;
  view->lines = lines;
  view->line_count = (int32_t)count;
  view->ids = ids;
  *after = source + at + 1u;
  return 1;
}

static void free_indexed_text(text_view *view) {
  free(view->ids);
  free(view->lines);
  memset(view, 0, sizeof(*view));
}

static int assign_line_ids(text_view *view, intern_table *table) {
  for (int32_t i = 0; i < view->line_count; i++) {
    line_span *line = &view->lines[i];
    const uint32_t hash = hash_span(view->text + line->start, line->len);
    const int32_t id = intern_line(table, view->text, line->start, line->len, hash);
    if (id < 0) return 0;
    line->hash = hash;
    view->ids[i] = id;
  }
  return 1;
}

static int assign_indexed_ids(text_view *view, intern_table *table) {
  for (int32_t i = 0; i < view->line_count; i++) {
    line_span *line = &view->lines[i];
    const int32_t id = intern_line(
        table,
        view->text,
        line->start,
        line->len,
        line->hash);
    if (id < 0) return 0;
    view->ids[i] = id;
  }
  return 1;
}

static int workspace_init(workspace *w, int32_t old_len, int32_t new_len) {
  const size_t max_edit = (size_t)old_len + (size_t)new_len;
  const size_t v_len = 2u * max_edit + 5u;
  const size_t run_cap = 2u * max_edit + 4u;
  w->v = (int32_t *)malloc(v_len * sizeof(int32_t));
  w->reverse_kind = (int32_t *)malloc(run_cap * sizeof(int32_t));
  w->reverse_count = (int32_t *)malloc(run_cap * sizeof(int32_t));
  w->runs = (int32_t *)malloc(2u * run_cap * sizeof(int32_t));
  w->trace_cap = 4096;
  w->trace = (uint16_t *)malloc(w->trace_cap * sizeof(uint16_t));
  w->reverse_cap = run_cap;
  w->run_cap = run_cap;
  if (w->v == NULL || w->reverse_kind == NULL || w->reverse_count == NULL ||
      w->runs == NULL || w->trace == NULL) {
    free(w->v);
    free(w->trace);
    free(w->reverse_kind);
    free(w->reverse_count);
    free(w->runs);
    memset(w, 0, sizeof(*w));
    return 0;
  }
  return 1;
}

static void workspace_free(workspace *w) {
  free(w->v);
  free(w->trace);
  free(w->reverse_kind);
  free(w->reverse_count);
  free(w->runs);
  memset(w, 0, sizeof(*w));
}

static int ensure_trace(workspace *w, size_t needed) {
  if (needed <= w->trace_cap) return 1;
  size_t next = w->trace_cap;
  while (next < needed) {
    if (next > SIZE_MAX / 2u) return 0;
    next *= 2u;
  }
  uint16_t *p = (uint16_t *)realloc(w->trace, next * sizeof(uint16_t));
  if (p == NULL) return 0;
  w->trace = p;
  w->trace_cap = next;
  return 1;
}

static inline size_t trace_index(int32_t d, int32_t k) {
  return (size_t)d * (size_t)(d + 1) / 2u + (size_t)((k + d) >> 1);
}

static int append_run(workspace *w, int32_t *count, int32_t kind, int32_t amount) {
  if (amount <= 0) return 1;
  if (*count > 0 && w->runs[(size_t)(*count - 1) * 2u] == kind) {
    w->runs[(size_t)(*count - 1) * 2u + 1u] += amount;
    return 1;
  }
  if ((size_t)*count >= w->run_cap) return 0;
  w->runs[(size_t)*count * 2u] = kind;
  w->runs[(size_t)*count * 2u + 1u] = amount;
  (*count)++;
  return 1;
}

static int exact_middle(
    const int32_t *old_ids,
    const int32_t *new_ids,
    int32_t old_len,
    int32_t new_len,
    workspace *w,
    int32_t *run_count) {
  if (old_len == 0) return append_run(w, run_count, INSERT, new_len);
  if (new_len == 0) return append_run(w, run_count, OP_DELETE, old_len);
  if (old_len > 65530 || new_len > 65530) return 0;

  const int32_t max_edit = old_len + new_len;
  const int32_t offset = max_edit + 2;
  int32_t *v = w->v;
  for (int32_t k = -1; k <= 1; k++) v[offset + k] = UNREACHABLE;

  int32_t x = -1;
  int32_t y = -1;
  while (x + 1 < old_len && y + 1 < new_len &&
         old_ids[x + 1] == new_ids[y + 1]) {
    x++;
    y++;
  }
  v[offset] = x;

  size_t trace_used = 1;
  w->trace[0] = (uint16_t)(x + 1);
  if (x + 1 >= old_len && y + 1 >= new_len) {
    return append_run(w, run_count, KEEP, x + 1);
  }

  int32_t end_d = -1;
  int32_t end_k = 0;
  for (int32_t d = 1; d <= max_edit; d++) {
    if (!ensure_trace(w, trace_used + (size_t)d + 1u)) return 0;
    for (int32_t k = -d; k <= d; k += 2) {
      const int32_t remove_x = k > -d ? v[offset + k - 1] : UNREACHABLE;
      const int32_t add_x = k < d ? v[offset + k + 1] : UNREACHABLE;
      const int can_remove = remove_x != UNREACHABLE && remove_x + 1 < old_len;
      const int can_add = add_x != UNREACHABLE && add_x - k < new_len;
      if (!can_remove && !can_add) {
        v[offset + k] = UNREACHABLE;
        w->trace[trace_used++] = UINT16_MAX;
        continue;
      }
      const int32_t by_deletion = can_remove ? remove_x + 1 : UNREACHABLE;
      const int32_t by_insertion = can_add ? add_x : UNREACHABLE;
      const int deletion = by_deletion >= by_insertion;
      int32_t point = deletion ? by_deletion : by_insertion;
      while (point + 1 < old_len && point - k + 1 < new_len &&
             old_ids[point + 1] == new_ids[point - k + 1]) {
        point++;
      }
      v[offset + k] = point;
      w->trace[trace_used++] = (uint16_t)(point + 1);
      if (point + 1 >= old_len && point - k + 1 >= new_len) {
        end_d = d;
        end_k = k;
        break;
      }
    }
    if (end_d >= 0) break;
  }
  if (end_d < 0) return 0;

  int32_t reverse_used = 0;
  int32_t d = end_d;
  int32_t k = end_k;
  while (d > 0) {
    const int32_t remove_x = k > -d
        ? (w->trace[trace_index(d - 1, k - 1)] == UINT16_MAX
               ? UNREACHABLE
               : (int32_t)w->trace[trace_index(d - 1, k - 1)] - 1)
        : UNREACHABLE;
    const int32_t add_x = k < d
        ? (w->trace[trace_index(d - 1, k + 1)] == UINT16_MAX
               ? UNREACHABLE
               : (int32_t)w->trace[trace_index(d - 1, k + 1)] - 1)
        : UNREACHABLE;
    const int can_remove = remove_x != UNREACHABLE && remove_x + 1 < old_len;
    const int can_add = add_x != UNREACHABLE && add_x - k < new_len;
    const int32_t by_deletion = can_remove ? remove_x + 1 : UNREACHABLE;
    const int32_t by_insertion = can_add ? add_x : UNREACHABLE;
    const int deletion = by_deletion >= by_insertion;
    const int32_t before = deletion ? by_deletion : by_insertion;
    const int32_t after = (int32_t)w->trace[trace_index(d, k)] - 1;
    const int32_t snake = after - before;
    if (snake > 0) {
      w->reverse_kind[reverse_used] = KEEP;
      w->reverse_count[reverse_used++] = snake;
    }
    w->reverse_kind[reverse_used] = deletion ? OP_DELETE : INSERT;
    w->reverse_count[reverse_used++] = 1;
    k = deletion ? k - 1 : k + 1;
    d--;
  }
  if (w->trace[0] > 0) {
    w->reverse_kind[reverse_used] = KEEP;
    w->reverse_count[reverse_used++] = (int32_t)w->trace[0];
  }
  for (int32_t i = reverse_used - 1; i >= 0; i--) {
    if (!append_run(w, run_count, w->reverse_kind[i], w->reverse_count[i])) return 0;
  }
  return 1;
}

static int diff_runs(
    const int32_t *old_ids,
    const int32_t *new_ids,
    int32_t old_len,
    int32_t new_len,
    workspace *w) {
  int32_t run_count = 0;
  int32_t prefix = 0;
  while (prefix < old_len && prefix < new_len &&
         old_ids[prefix] == new_ids[prefix]) {
    prefix++;
  }
  int32_t suffix = 0;
  while (suffix < old_len - prefix && suffix < new_len - prefix &&
         old_ids[old_len - 1 - suffix] == new_ids[new_len - 1 - suffix]) {
    suffix++;
  }
  if (!append_run(w, &run_count, KEEP, prefix)) return -1;
  if (!exact_middle(
          old_ids + prefix,
          new_ids + prefix,
          old_len - prefix - suffix,
          new_len - prefix - suffix,
          w,
          &run_count)) {
    return -1;
  }
  if (!append_run(w, &run_count, KEEP, suffix)) return -1;
  return run_count;
}

static int build_centers(
    const int32_t *old_ids,
    const int32_t *new_ids,
    int32_t old_len,
    int32_t new_len,
    int32_t id_limit,
    workspace *w,
    int32_t *centers,
    int32_t *center_count) {
  int ok = 0;
  uint64_t *positions = NULL;
  uint32_t *pairs = NULL;
  int32_t *previous = NULL;
  int32_t *tail_value = NULL;
  int32_t *tail_pair = NULL;
  anchor_span *anchors = NULL;
  const int32_t minimum = ANCHOR_MIN;
  const int32_t trim = ANCHOR_TRIM;
#ifdef PROFILE
  clock_t profile_start = clock();
#endif

  const size_t id_count = (size_t)(id_limit > 0 ? id_limit : 1);
  const size_t pair_cap = (size_t)old_len + (size_t)new_len + 1u;
  positions = (uint64_t *)calloc(id_count, sizeof(uint64_t));
  pairs = (uint32_t *)malloc(pair_cap * sizeof(uint32_t));
  previous = (int32_t *)malloc(pair_cap * sizeof(int32_t));
  tail_value = (int32_t *)malloc(pair_cap * sizeof(int32_t));
  tail_pair = (int32_t *)malloc(pair_cap * sizeof(int32_t));
  anchors = (anchor_span *)malloc(pair_cap * sizeof(anchor_span));
  if (positions == NULL || pairs == NULL || previous == NULL ||
      tail_value == NULL || tail_pair == NULL || anchors == NULL) {
    goto done;
  }

  for (int32_t i = 0; i < old_len; i++) {
    int32_t id = old_ids[i];
    uint64_t packed = positions[id];
    uint32_t old_pos = (uint32_t)packed;
    old_pos = old_pos == 0 ? (uint32_t)i + 1u : UINT32_MAX;
    positions[id] = (packed & 0xffffffff00000000ull) | old_pos;
  }
  for (int32_t i = 0; i < new_len; i++) {
    int32_t id = new_ids[i];
    uint64_t packed = positions[id];
    uint32_t new_pos = (uint32_t)(packed >> 32);
    new_pos = new_pos == 0 ? (uint32_t)i + 1u : UINT32_MAX;
    positions[id] = ((uint64_t)new_pos << 32) | (uint32_t)packed;
  }
#ifdef PROFILE
  clock_t profile_maps = clock();
#endif

  int32_t pair_count = 0;
  for (int32_t i = 0; i < new_len; i++) {
    int32_t id = new_ids[i];
    uint64_t packed = positions[id];
    uint32_t old_pos = (uint32_t)packed;
    uint32_t new_pos = (uint32_t)(packed >> 32);
    if (old_pos != 0 && old_pos != UINT32_MAX &&
        new_pos != 0 && new_pos != UINT32_MAX) {
      pairs[pair_count++] = ((uint32_t)i << 16) | (old_pos - 1u);
    }
  }
  if (pair_count == 0) {
    centers[0] = 0;
    *center_count = 1;
    ok = 1;
    goto done;
  }
#ifdef PROFILE
  clock_t profile_pairs = clock();
#endif

  int32_t lis_len = 0;
  for (int32_t p = 0; p < pair_count; p++) {
    int32_t value = (int32_t)(pairs[p] & 0xffffu);
    int32_t low = 0;
    int32_t high = lis_len;
    while (low < high) {
      int32_t middle = (low + high) >> 1;
      if (tail_value[middle] < value) low = middle + 1;
      else high = middle;
    }
    previous[p] = low == 0 ? -1 : tail_pair[low - 1];
    tail_value[low] = value;
    tail_pair[low] = p;
    if (low == lis_len) lis_len++;
  }
#ifdef PROFILE
  clock_t profile_lis = clock();
#endif

  int32_t pair = tail_pair[lis_len - 1];
  for (int32_t at = lis_len - 1; at >= 0; at--) {
    tail_pair[at] = pair;
    pair = previous[pair];
  }

  int32_t anchor_count = 0;
  int32_t start = 0;
  while (start < lis_len) {
    int32_t end = start + 1;
    while (
      end < lis_len &&
      (int32_t)(pairs[tail_pair[end]] & 0xffffu) ==
          (int32_t)(pairs[tail_pair[end - 1]] & 0xffffu) + 1 &&
      (int32_t)(pairs[tail_pair[end]] >> 16) ==
          (int32_t)(pairs[tail_pair[end - 1]] >> 16) + 1
    ) {
      end++;
    }
    if (end - start >= minimum) {
      anchors[anchor_count].old_pos =
          (int32_t)(pairs[tail_pair[start + trim]] & 0xffffu);
      anchors[anchor_count].new_pos =
          (int32_t)(pairs[tail_pair[start + trim]] >> 16);
      anchors[anchor_count].len = end - start - 2 * trim;
      anchor_count++;
    }
    start = end;
  }
  anchors[anchor_count].old_pos = old_len;
  anchors[anchor_count].new_pos = new_len;
  anchors[anchor_count].len = 0;
  anchor_count++;

#ifdef PROFILE
  fprintf(
      stderr,
      "anchors pairs=%d lis=%d anchors=%d\n",
      pair_count,
      lis_len,
      anchor_count - 1);
#endif

  int32_t center_len = 1;
  centers[0] = 0;
  int32_t old_at = 0;
  int32_t new_at = 0;
  for (int32_t at = 0; at < anchor_count; at++) {
    int32_t segment_old = anchors[at].old_pos - old_at;
    int32_t segment_new = anchors[at].new_pos - new_at;
    int32_t run_count = 0;
    int32_t segment_count = diff_runs(
        old_ids + old_at,
        new_ids + new_at,
        segment_old,
        segment_new,
        w);
    if (segment_count < 0) goto done;

    const int32_t diagonal_base = old_at - new_at;
    int32_t position_old = 0;
    int32_t position_new = 0;
    for (int32_t run = 0; run < segment_count; run++) {
      int32_t kind = w->runs[(size_t)run * 2u];
      int32_t amount = w->runs[(size_t)run * 2u + 1u];
      if (kind == KEEP) {
        position_old += amount;
        position_new += amount;
      } else if (kind == OP_DELETE) {
        for (int32_t i = 0; i < amount; i++) {
          position_old++;
          centers[center_len++] = diagonal_base + position_old - position_new;
        }
      } else {
        for (int32_t i = 0; i < amount; i++) {
          position_new++;
          centers[center_len++] = diagonal_base + position_old - position_new;
        }
      }
    }

    if (anchors[at].len > 0) {
      old_at = anchors[at].old_pos + anchors[at].len;
      new_at = anchors[at].new_pos + anchors[at].len;
    }
  }
  *center_count = center_len;
#ifdef PROFILE
  clock_t profile_segments = clock();
  fprintf(
      stderr,
      "centers=%d maps=%.3f pairs=%.3f lis=%.3f segments=%.3f\n",
      center_len,
      (double)(profile_maps - profile_start) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_pairs - profile_maps) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_lis - profile_pairs) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_segments - profile_lis) / CLOCKS_PER_SEC * 1000.0);
#endif
  ok = 1;

done:
  free(positions);
  free(pairs);
  free(previous);
  free(tail_value);
  free(tail_pair);
  free(anchors);
  return ok;
}

static int banded_backtrack(
    const int32_t *centers,
    int32_t center_count,
    const int32_t *old_ids,
    const int32_t *new_ids,
    int32_t old_len,
    int32_t new_len,
    workspace *w) {
  const int32_t edit_count = center_count - 1;
  if (edit_count < 0) return 0;

  size_t state_count = (size_t)(edit_count + 1) * BAND_STATES;
  int32_t *trace_x = (int32_t *)malloc(state_count * sizeof(int32_t));
  int32_t *trace_k = (int32_t *)malloc(state_count * sizeof(int32_t));
  int8_t *trace_previous = (int8_t *)malloc(state_count);
  int8_t *trace_operation = (int8_t *)malloc(state_count);
  if (trace_x == NULL || trace_k == NULL || trace_previous == NULL ||
      trace_operation == NULL) {
    free(trace_x);
    free(trace_k);
    free(trace_previous);
    free(trace_operation);
    return -1;
  }

  int32_t x = -1;
  int32_t y = -1;
  while (x + 1 < old_len && y + 1 < new_len &&
         old_ids[x + 1] == new_ids[y + 1]) {
    x++;
    y++;
  }
  trace_x[0] = x;
  trace_k[0] = 0;
  trace_previous[0] = -1;
  trace_operation[0] = -1;

  int32_t previous_k[BAND_STATES] = {0};
  int32_t previous_x[BAND_STATES] = {0};
  previous_x[0] = x;
  for (int32_t slot = 1; slot < BAND_STATES; slot++) {
    previous_x[slot] = UNREACHABLE;
  }
  int32_t previous_count = 1;
  int32_t end_slot = -1;
  for (int32_t d = 1; d <= edit_count; d++) {
    int32_t center = centers[d];
    int32_t low = center - BAND_RADIUS > -d ? center - BAND_RADIUS : -d;
    int32_t high = center + BAND_RADIUS < d ? center + BAND_RADIUS : d;
    if (((low ^ d) & 1) != 0) low++;
    if (((high ^ d) & 1) != 0) high--;

    int32_t current_k[BAND_STATES] = {0};
    int32_t current_x[BAND_STATES] = {0};
    for (int32_t slot = 0; slot < BAND_STATES; slot++) {
      current_x[slot] = UNREACHABLE;
    }
    int32_t current_count = 0;
    end_slot = -1;
    for (int32_t k = low; k <= high && current_count < BAND_STATES; k += 2) {
      int32_t remove_x = UNREACHABLE;
      int32_t add_x = UNREACHABLE;
      int8_t remove_slot = -1;
      int8_t add_slot = -1;
      for (int32_t slot = 0; slot < previous_count; slot++) {
        if (previous_k[slot] == k - 1) {
          remove_x = previous_x[slot];
          remove_slot = (int8_t)slot;
        }
        if (previous_k[slot] == k + 1) {
          add_x = previous_x[slot];
          add_slot = (int8_t)slot;
        }
      }
      int can_remove = remove_x != UNREACHABLE && remove_x + 1 < old_len;
      int can_add = add_x != UNREACHABLE && add_x - k < new_len;
      if (!can_remove && !can_add) continue;
      int32_t by_deletion = can_remove ? remove_x + 1 : UNREACHABLE;
      int32_t by_insertion = can_add ? add_x : UNREACHABLE;
      int deletion = by_deletion >= by_insertion;
      int32_t point = deletion ? by_deletion : by_insertion;
      while (point + 1 < old_len && point - k + 1 < new_len &&
             old_ids[point + 1] == new_ids[point - k + 1]) {
        point++;
      }
      size_t trace_at = (size_t)d * BAND_STATES + (size_t)current_count;
      trace_x[trace_at] = point;
      trace_k[trace_at] = k;
      trace_previous[trace_at] = deletion ? remove_slot : add_slot;
      trace_operation[trace_at] = deletion ? OP_DELETE : INSERT;
      if (point + 1 >= old_len && point - k + 1 >= new_len) {
        end_slot = current_count;
      }
      current_k[current_count] = k;
      current_x[current_count] = point;
      current_count++;
    }
    if (current_count == 0) {
#ifdef PROFILE
      fprintf(
          stderr,
          "banded no state d=%d center=%d low=%d high=%d\n",
          d,
          center,
          low,
          high);
#endif
      free(trace_x);
      free(trace_k);
      free(trace_previous);
      free(trace_operation);
      return -1;
    }
    for (int32_t at = 0; at < current_count; at++) {
      previous_k[at] = current_k[at];
      previous_x[at] = current_x[at];
    }
    previous_count = current_count;
    if (end_slot >= 0 && d == edit_count) break;
  }
  if (end_slot < 0) {
#ifdef PROFILE
    fprintf(stderr, "banded no end edits=%d\n", edit_count);
#endif
    free(trace_x);
    free(trace_k);
    free(trace_previous);
    free(trace_operation);
    return -1;
  }

  int32_t reverse_count = 0;
  int32_t d = edit_count;
  int32_t slot = end_slot;
  while (d > 0) {
    size_t trace_at = (size_t)d * BAND_STATES + (size_t)slot;
    int8_t previous_slot = trace_previous[trace_at];
    int kind = trace_operation[trace_at];
    if (previous_slot < 0) {
#ifdef PROFILE
      fprintf(stderr, "banded bad previous d=%d slot=%d\n", d, slot);
#endif
      free(trace_x);
      free(trace_k);
      free(trace_previous);
      free(trace_operation);
      return -1;
    }
    size_t previous_at = (size_t)(d - 1) * BAND_STATES + (size_t)previous_slot;
    int32_t before = kind == OP_DELETE ? trace_x[previous_at] + 1 : trace_x[previous_at];
    int32_t snake = trace_x[trace_at] - before;
    if (snake > 0) {
      w->reverse_kind[reverse_count] = KEEP;
      w->reverse_count[reverse_count++] = snake;
    }
    w->reverse_kind[reverse_count] = kind;
    w->reverse_count[reverse_count++] = 1;
    slot = previous_slot;
    d--;
  }
  if (trace_x[0] > 0) {
    w->reverse_kind[reverse_count] = KEEP;
    w->reverse_count[reverse_count++] = trace_x[0];
  }

  int32_t run_count = 0;
  for (int32_t i = reverse_count - 1; i >= 0; i--) {
    if (!append_run(w, &run_count, w->reverse_kind[i], w->reverse_count[i])) {
      free(trace_x);
      free(trace_k);
      free(trace_previous);
      free(trace_operation);
      return -1;
    }
  }
  free(trace_x);
  free(trace_k);
  free(trace_previous);
  free(trace_operation);
  return run_count;
}

static int anchored_runs(
    const int32_t *old_ids,
    const int32_t *new_ids,
    int32_t old_len,
    int32_t new_len,
    int32_t id_limit,
    workspace *w) {
#ifdef PROFILE
  clock_t anchored_start = clock();
#endif
  int32_t prefix = 0;
  while (prefix < old_len && prefix < new_len &&
         old_ids[prefix] == new_ids[prefix]) {
    prefix++;
  }
  int32_t suffix = 0;
  while (suffix < old_len - prefix && suffix < new_len - prefix &&
         old_ids[old_len - 1 - suffix] == new_ids[new_len - 1 - suffix]) {
    suffix++;
  }

  int32_t middle_old = old_len - prefix - suffix;
  int32_t middle_new = new_len - prefix - suffix;
  size_t center_cap = (size_t)middle_old + (size_t)middle_new + 1u;
  int32_t *centers = (int32_t *)malloc(center_cap * sizeof(int32_t));
  if (centers == NULL) return -1;
  int32_t center_count = 0;
  if (!build_centers(
          old_ids + prefix,
          new_ids + prefix,
          middle_old,
          middle_new,
          id_limit,
          w,
          centers,
          &center_count)) {
    free(centers);
    return -1;
  }
#ifdef PROFILE
  clock_t centers_done = clock();
#endif

  int32_t run_count = banded_backtrack(
      centers,
      center_count,
      old_ids + prefix,
      new_ids + prefix,
      middle_old,
      middle_new,
      w);
#ifdef PROFILE
  clock_t banded_done = clock();
  fprintf(
      stderr,
      "anchored centers=%.3f banded=%.3f\n",
      (double)(centers_done - anchored_start) / CLOCKS_PER_SEC * 1000.0,
      (double)(banded_done - centers_done) / CLOCKS_PER_SEC * 1000.0);
#endif
  free(centers);
  if (run_count < 0) return -1;

  if (prefix > 0) {
    if (run_count >= (int32_t)w->run_cap) return -1;
    memmove(
        w->runs + 2,
        w->runs,
        (size_t)run_count * 2u * sizeof(int32_t));
    w->runs[0] = KEEP;
    w->runs[1] = prefix;
    run_count++;
  }
  if (suffix > 0 && !append_run(w, &run_count, KEEP, suffix)) return -1;
  return run_count;
}

static int output_init(output_buffer *out, size_t wanted) {
  if (wanted < 1024u) wanted = 1024u;
  out->data = (char *)malloc(wanted);
  if (out->data == NULL) return 0;
  out->cap = wanted;
  out->len = 0;
  return 1;
}

static int output_reserve(output_buffer *out, size_t extra) {
  if (extra > SIZE_MAX - out->len) return 0;
  size_t wanted = out->len + extra;
  if (wanted <= out->cap) return 1;
  size_t next = out->cap;
  while (next < wanted) {
    if (next > SIZE_MAX / 2u) return 0;
    next *= 2u;
  }
  char *p = (char *)realloc(out->data, next);
  if (p == NULL) return 0;
  out->data = p;
  out->cap = next;
  return 1;
}

static int output_ascii(output_buffer *out, const char *text, size_t len) {
  if (!output_reserve(out, len)) return 0;
  memcpy(out->data + out->len, text, len);
  out->len += len;
  return 1;
}

static int output_char(output_buffer *out, char value) {
  if (!output_reserve(out, 1u)) return 0;
  out->data[out->len++] = value;
  return 1;
}

static int output_bytes(output_buffer *out, const char *text, size_t len) {
  if (len == 0) return 1;
  if (!output_reserve(out, len)) return 0;
  memcpy(out->data + out->len, text, len);
  out->len += len;
  return 1;
}

static int output_fmt(output_buffer *out, const char *format, int a, int b, int c, int d) {
  char text[160];
  int len = snprintf(text, sizeof(text), format, a, b, c, d);
  if (len < 0 || (size_t)len >= sizeof(text)) return 0;
  return output_ascii(out, text, (size_t)len);
}

static int output_header(
    output_buffer *out,
    int old_count,
    int new_count,
    int hunk_count,
    int deleted,
    int inserted,
    int json) {
  char text[192];
  int len = snprintf(
      text,
      sizeof(text),
      "makefun-diff/1 old=%d new=%d hunks=%d deleted=%d inserted=%d",
      old_count,
      new_count,
      hunk_count,
      deleted,
      inserted);
  if (len < 0 || (size_t)len >= sizeof(text)) return 0;
  if (!output_ascii(out, text, (size_t)len)) return 0;
  return output_ascii(out, json ? "\\n" : "\n", json ? 2u : 1u);
}

static int write_line(
    output_buffer *out,
    char op,
    const text_view *view,
    int32_t index,
    int json) {
  const line_span *line = &view->lines[index];
  const size_t marker_len = line->has_newline ? 0u : (json ? 5u : 3u);
  if (!output_reserve(out, 1u + line->len + marker_len)) return 0;
  char *write = out->data + out->len;
  *write++ = op;
  memcpy(write, view->text + line->start, line->len);
  write += line->len;
  if (marker_len > 0) {
    const char *marker = json ? "\\n%\\n" : "\n%\n";
    memcpy(write, marker, marker_len);
    write += marker_len;
  }
  out->len = (size_t)(write - out->data);
  return 1;
}

static int make_patch(
    const text_view *old_view,
    const text_view *new_view,
    const int32_t *runs,
    int32_t run_count,
    output_buffer *out,
    int json) {
  const int32_t n = old_view->line_count;
  const int32_t m = new_view->line_count;
  const size_t change_cap = (size_t)run_count + 1u;
  change *changes = (change *)malloc(change_cap * sizeof(change));
  if (changes == NULL) return 0;
  int32_t change_count = 0;
  int32_t old_pos = 0;
  int32_t new_pos = 0;
  int32_t deleted = 0;
  int32_t inserted = 0;
  int32_t in_change = 0;
  for (int32_t i = 0; i < run_count; i++) {
    const int32_t kind = runs[(size_t)i * 2u];
    const int32_t amount = runs[(size_t)i * 2u + 1u];
    if (kind == KEEP) {
      old_pos += amount;
      new_pos += amount;
      in_change = 0;
      continue;
    }
    if (!in_change) {
      changes[change_count].old_pos = old_pos;
      changes[change_count].new_pos = new_pos;
      changes[change_count].deleted = 0;
      changes[change_count].inserted = 0;
      change_count++;
      in_change = 1;
    }
    change *current = &changes[change_count - 1];
    if (kind == OP_DELETE) {
      current->deleted += amount;
      old_pos += amount;
      deleted += amount;
    } else {
      current->inserted += amount;
      new_pos += amount;
      inserted += amount;
    }
  }

  int32_t *hunk_start = (int32_t *)malloc(change_cap * sizeof(int32_t));
  int32_t *hunk_end = (int32_t *)malloc(change_cap * sizeof(int32_t));
  if (hunk_start == NULL || hunk_end == NULL) {
    free(changes);
    free(hunk_start);
    free(hunk_end);
    return 0;
  }
  int32_t hunk_count = 0;
  for (int32_t i = 0; i < change_count; i++) {
    const change *current = &changes[i];
    const change *previous = i == 0 ? NULL : &changes[i - 1];
    if (hunk_count == 0 ||
        previous == NULL ||
        current->old_pos - (previous->old_pos + previous->deleted) > 2 * CONTEXT) {
      hunk_start[hunk_count] = i;
      hunk_end[hunk_count] = i + 1;
      hunk_count++;
    } else {
      hunk_end[hunk_count - 1] = i + 1;
    }
  }

  if (!output_header(out, n, m, hunk_count, deleted, inserted, json)) {
    free(changes);
    free(hunk_start);
    free(hunk_end);
    return 0;
  }
  for (int32_t h = 0; h < hunk_count; h++) {
    const change *first = &changes[hunk_start[h]];
    const change *last = &changes[hunk_end[h] - 1];
    const int32_t old_start = first->old_pos > CONTEXT ? first->old_pos - CONTEXT : 0;
    const int32_t new_start = first->new_pos - (first->old_pos - old_start);
    const int32_t after = n - (last->old_pos + last->deleted);
    const int32_t tail = after < CONTEXT ? after : CONTEXT;
    const int32_t old_end = last->old_pos + last->deleted + tail;
    const int32_t new_end = last->new_pos + last->inserted + tail;
    if (!output_fmt(
            out,
            json ? "@ %d %d %d %d\\n" : "@ %d %d %d %d\n",
            old_start + 1,
            old_end - old_start,
            new_start + 1,
            new_end - new_start)) {
      free(changes);
      free(hunk_start);
      free(hunk_end);
      return 0;
    }
    int32_t at = old_start;
    for (int32_t i = hunk_start[h]; i < hunk_end[h]; i++) {
      const change *current = &changes[i];
      while (at < current->old_pos) {
        if (!write_line(out, '=', old_view, at++, json)) goto fail;
      }
      for (int32_t j = 0; j < current->deleted; j++) {
        if (!write_line(out, '-', old_view, current->old_pos + j, json)) {
          goto fail;
        }
      }
      for (int32_t j = 0; j < current->inserted; j++) {
        if (!write_line(out, '+', new_view, current->new_pos + j, json)) {
          goto fail;
        }
      }
      at = current->old_pos + current->deleted;
    }
    while (at < old_end) {
      if (!write_line(out, '=', old_view, at++, json)) goto fail;
    }
  }
  free(changes);
  free(hunk_start);
  free(hunk_end);
  return 1;
fail:
  free(changes);
  free(hunk_start);
  free(hunk_end);
  return 0;
}

static int run_native(
    napi_env env,
    napi_value old_value,
    napi_value new_value,
    int anchored,
    napi_value *result) {
  text_view old_view = {0};
  text_view new_view = {0};
  intern_table table = {0};
  workspace work = {0};
  output_buffer out = {0};
  int ok = 0;
#ifdef PROFILE
  clock_t profile_start = clock();
  clock_t profile_read_old = profile_start;
  clock_t profile_read_new = profile_start;
  clock_t profile_intern_init = profile_start;
  clock_t profile_intern_old = profile_start;
  intern_probes = 0;
  intern_compares = 0;
#endif

#ifdef PROFILE
  clock_t profile_read_old_start = clock();
#endif
  if (!read_text(env, old_value, &old_view)) goto done;
  if (!read_text(env, new_value, &new_view)) goto done;
#ifdef PROFILE
  profile_read_old = clock();
  profile_read_new = profile_read_old;
  profile_intern_init = profile_read_old;
  profile_intern_old = profile_read_old;
#endif
  const uint32_t line_limit =
      (uint32_t)(old_view.line_count + new_view.line_count + 1);
  if (!intern_init(&table, line_limit)) goto done;
#ifdef PROFILE
  profile_intern_init = clock();
#endif
  if (!assign_line_ids(&old_view, &table)) goto done;
#ifdef PROFILE
  profile_intern_old = clock();
#endif
  if (!assign_line_ids(&new_view, &table)) goto done;
#ifdef PROFILE
  clock_t profile_parse = clock();
#endif

  const int32_t n = old_view.line_count;
  const int32_t m = new_view.line_count;
  if (n > 65530 || m > 65530) goto done;
  if (!workspace_init(&work, n, m)) goto done;
  int32_t run_count = anchored
      ? anchored_runs(old_view.ids, new_view.ids, n, m, (int32_t)table.used, &work)
      : -1;
  if (run_count < 0) run_count = diff_runs(old_view.ids, new_view.ids, n, m, &work);
  if (run_count < 0) goto done;
#ifdef PROFILE
  clock_t profile_diff = clock();
#endif

  size_t wanted = (size_t)old_view.text_len + (size_t)new_view.text_len +
                  4u * (size_t)(n + m) + 1024u;
  if (!output_init(&out, wanted)) goto done;
  if (!make_patch(
          &old_view,
          &new_view,
          work.runs,
          run_count,
          &out,
          0)) {
    goto done;
  }
#ifdef PROFILE
  clock_t profile_patch = clock();
  fprintf(
      stderr,
      "native profile parse=%.3f diff=%.3f patch=%.3f total=%.3f\n",
      (double)(profile_parse - profile_start) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_diff - profile_parse) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_patch - profile_diff) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_patch - profile_start) / CLOCKS_PER_SEC * 1000.0);
  fprintf(
      stderr,
      "parse detail read=%.3f init=%.3f intern=%.3f\n",
      (double)(profile_read_new - profile_read_old_start) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_intern_init - profile_read_new) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_parse - profile_read_new) / CLOCKS_PER_SEC * 1000.0);
  fprintf(
      stderr,
      "intern probes=%llu compares=%llu\n",
      (unsigned long long)intern_probes,
      (unsigned long long)intern_compares);
#endif
  if (napi_create_string_latin1(env, out.data, out.len, result) != napi_ok) {
    goto done;
  }
  ok = 1;

done:
  free_text(&old_view);
  free_text(&new_view);
  intern_free(&table);
  workspace_free(&work);
  free(out.data);
  return ok;
}

static int run_text_pair(
    text_view *old_view,
    text_view *new_view,
    output_buffer *out) {
  intern_table table = {0};
  workspace work = {0};
  int ok = 0;
#ifdef PROFILE
  clock_t profile_start = clock();
#endif

#ifdef RUNNER_DEBUG
  fprintf(
      stderr,
      "pair indexed old_lines=%d new_lines=%d\n",
      old_view->line_count,
      new_view->line_count);
#endif
  const uint32_t line_limit =
      (uint32_t)(old_view->line_count + new_view->line_count + 1);
  if (!intern_init(&table, line_limit)) goto done;
  if (!assign_indexed_ids(old_view, &table)) goto done;
  if (!assign_indexed_ids(new_view, &table)) goto done;
#ifdef PROFILE
  clock_t profile_intern = clock();
#endif
#ifdef RUNNER_DEBUG
  fprintf(stderr, "pair interned ids=%u\n", table.used);
#endif
  if (old_view->line_count > 65530 || new_view->line_count > 65530) goto done;
  if (!workspace_init(&work, old_view->line_count, new_view->line_count)) {
    goto done;
  }

  int32_t run_count = anchored_runs(
      old_view->ids,
      new_view->ids,
      old_view->line_count,
      new_view->line_count,
      (int32_t)table.used,
      &work);
  if (run_count < 0) {
    run_count = diff_runs(
        old_view->ids,
        new_view->ids,
        old_view->line_count,
        new_view->line_count,
        &work);
  }
  if (run_count < 0) goto done;
#ifdef PROFILE
  clock_t profile_diff = clock();
#endif
#ifdef RUNNER_DEBUG
  fprintf(stderr, "pair runs=%d\n", run_count);
#endif

  const size_t wanted =
      old_view->text_len + new_view->text_len +
      4u * (size_t)(old_view->line_count + new_view->line_count) + 1024u;
  if (!output_init(out, wanted)) goto done;
  if (!output_char(out, '"')) goto done;
  if (!make_patch(
          old_view,
          new_view,
          work.runs,
          run_count,
          out,
          1)) {
    free(out->data);
    memset(out, 0, sizeof(*out));
    goto done;
  }
  if (!output_char(out, '"')) goto done;
#ifdef PROFILE
  clock_t profile_patch = clock();
  fprintf(
      stderr,
      "pair profile intern=%.3f diff=%.3f patch=%.3f total=%.3f\n",
      (double)(profile_intern - profile_start) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_diff - profile_intern) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_patch - profile_diff) / CLOCKS_PER_SEC * 1000.0,
      (double)(profile_patch - profile_start) / CLOCKS_PER_SEC * 1000.0);
#endif
#ifdef RUNNER_DEBUG
  fprintf(stderr, "pair patch=%zu\n", out->len);
#endif
  ok = 1;

done:
  intern_free(&table);
  workspace_free(&work);
  return ok;
}

static int read_whole_file(const char *path, char **data, size_t *len) {
  FILE *file = open_path(path, "rb");
  if (file == NULL) return 0;
  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return 0;
  }
  long size = ftell(file);
  if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
    fclose(file);
    return 0;
  }
  char *buffer = (char *)malloc((size_t)size + 1u);
  if (buffer == NULL) {
    fclose(file);
    return 0;
  }
  size_t copied = fread(buffer, 1u, (size_t)size, file);
  fclose(file);
  if (copied != (size_t)size) {
    free(buffer);
    return 0;
  }
  buffer[copied] = 0;
  *data = buffer;
  *len = copied;
  return 1;
}

static int write_whole_file(
    const char *path,
    const char *data,
    size_t len) {
  FILE *file = open_path(path, "wb");
  if (file == NULL) return 0;
  const size_t written = fwrite(data, 1u, len, file);
  const int closed = fclose(file) == 0;
  return written == len && closed;
}

static const char *find_unescaped(
    const char *from,
    const char *end,
    const char *needle,
    size_t needle_len) {
  while (from + needle_len <= end) {
    const char *found = strstr(from, needle);
    if (found == NULL || found + needle_len > end) return NULL;
    if (found == from || found[-1] != '\\') return found;
    from = found + 1;
  }
  return NULL;
}

static int run_cases_file(
    const char *input_path,
    const char *output_path) {
  char *source = NULL;
  size_t source_len = 0;
  output_buffer json = {0};
  int ok = 0;
  const char old_key[] = "\"old\":\"";
  const char new_key[] = "\"new\":\"";
#ifdef PROFILE
  clock_t runner_start = clock();
  double profile_index_old = 0;
  double profile_index_new = 0;
  double profile_pairs = 0;
  double profile_join = 0;
#endif
  if (!read_whole_file(input_path, &source, &source_len)) return 0;
#ifdef PROFILE
  clock_t runner_read = clock();
#endif
  if (!output_init(&json, source_len / 3u + 1024u)) goto done;
  if (!output_char(&json, '[')) goto done;

  const char *end = source + source_len;
  const char *cursor = source;
  int first = 1;
  while (cursor < end) {
#ifdef RUNNER_DEBUG
    fprintf(stderr, "runner find old\n");
#endif
    const char *old_at = find_unescaped(
        cursor, end, old_key, sizeof(old_key) - 1u);
    if (old_at == NULL) break;
    char *old_text = (char *)old_at + sizeof(old_key) - 1u;
    text_view old_view = {0};
    const char *old_after = NULL;
#ifdef PROFILE
    clock_t index_old_start = clock();
#endif
    if (!index_json_text(
            old_text,
            (size_t)(end - old_text),
            &old_view,
            &old_after)) {
      goto done;
    }
#ifdef RUNNER_DEBUG
    fprintf(stderr, "runner old=%d\n", old_view.line_count);
#endif
    const char *new_at = find_unescaped(
        old_after, end, new_key, sizeof(new_key) - 1u);
    if (new_at == NULL) {
      free_indexed_text(&old_view);
      goto done;
    }
#ifdef PROFILE
    clock_t index_old_end = clock();
    profile_index_old +=
        (double)(index_old_end - index_old_start) / CLOCKS_PER_SEC * 1000.0;
#endif
    char *new_text = (char *)new_at + sizeof(new_key) - 1u;
    text_view new_view = {0};
    const char *new_after = NULL;
#ifdef PROFILE
    clock_t index_new_start = clock();
#endif
    if (!index_json_text(
            new_text,
            (size_t)(end - new_text),
            &new_view,
            &new_after)) {
      free_indexed_text(&old_view);
      goto done;
    }
#ifdef PROFILE
    clock_t index_new_end = clock();
    profile_index_new +=
        (double)(index_new_end - index_new_start) / CLOCKS_PER_SEC * 1000.0;
#endif
#ifdef RUNNER_DEBUG
    fprintf(stderr, "runner new=%d\n", new_view.line_count);
#endif

    output_buffer patch = {0};
#ifdef PROFILE
    clock_t pair_start = clock();
#endif
    if (!run_text_pair(&old_view, &new_view, &patch)) {
      free_indexed_text(&old_view);
      free_indexed_text(&new_view);
      free(patch.data);
      goto done;
    }
#ifdef PROFILE
    profile_pairs +=
        (double)(clock() - pair_start) / CLOCKS_PER_SEC * 1000.0;
#endif
    free_indexed_text(&old_view);
    free_indexed_text(&new_view);
#ifdef RUNNER_DEBUG
    fprintf(stderr, "runner patch=%zu\n", patch.len);
#endif
    if (!first && !output_char(&json, ',')) {
      free(patch.data);
      goto done;
    }
    first = 0;
#ifdef PROFILE
    clock_t join_start = clock();
#endif
    if (!output_bytes(&json, patch.data, patch.len)) {
      free(patch.data);
      goto done;
    }
#ifdef PROFILE
    profile_join +=
        (double)(clock() - join_start) / CLOCKS_PER_SEC * 1000.0;
#endif
    free(patch.data);
    cursor = new_after;
#ifdef RUNNER_DEBUG
    fprintf(stderr, "runner next\n");
#endif
  }
  if (!output_char(&json, ']')) goto done;
  if (!write_whole_file(output_path, json.data, json.len)) goto done;
#ifdef PROFILE
  clock_t runner_done = clock();
  fprintf(
      stderr,
      "runner profile read=%.3f indexes=%.3f pairs=%.3f join=%.3f write=%.3f total=%.3f bytes=%zu\n",
      (double)(runner_read - runner_start) / CLOCKS_PER_SEC * 1000.0,
      profile_index_old + profile_index_new,
      profile_pairs,
      profile_join,
      (double)(runner_done - runner_read) / CLOCKS_PER_SEC * 1000.0 -
          profile_index_old - profile_index_new - profile_pairs - profile_join,
      (double)(runner_done - runner_start) / CLOCKS_PER_SEC * 1000.0,
      json.len);
#endif
  ok = 1;

done:
  free(source);
  free(json.data);
  return ok;
}

static napi_value native_patch_mode(
    napi_env env,
    napi_callback_info info,
    int anchored) {
  size_t argc = 2;
  napi_value argv[2];
  if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok || argc < 2) {
    napi_throw_type_error(env, NULL, "diffPatch takes two strings");
    return NULL;
  }
  size_t old_len = 0;
  size_t new_len = 0;
  if (napi_get_value_string_latin1(env, argv[0], NULL, 0, &old_len) != napi_ok ||
      napi_get_value_string_latin1(env, argv[1], NULL, 0, &new_len) != napi_ok) {
    napi_throw_type_error(env, NULL, "diffPatch takes two strings");
    return NULL;
  }
  napi_value result = NULL;
  if (!run_native(env, argv[0], argv[1], anchored, &result)) {
    napi_throw_error(env, NULL, "diffPatch could not allocate its workspace");
    return NULL;
  }
  return result;
}

static napi_value native_patch(napi_env env, napi_callback_info info) {
  return native_patch_mode(env, info, 0);
}

static napi_value native_patch_fast(napi_env env, napi_callback_info info) {
  return native_patch_mode(env, info, 1);
}

static napi_value native_run_cases(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  if (napi_get_cb_info(env, info, &argc, argv, NULL, NULL) != napi_ok ||
      argc < 2) {
    napi_throw_type_error(env, NULL, "runCases takes input and output paths");
    return NULL;
  }
  char input_path[4096];
  char output_path[4096];
  size_t input_len = 0;
  size_t output_len = 0;
  if (napi_get_value_string_utf8(
          env,
          argv[0],
          input_path,
          sizeof(input_path),
          &input_len) != napi_ok ||
      napi_get_value_string_utf8(
          env,
          argv[1],
          output_path,
          sizeof(output_path),
          &output_len) != napi_ok ||
      input_len >= sizeof(input_path) ||
      output_len >= sizeof(output_path)) {
    napi_throw_type_error(env, NULL, "runCases paths are too long");
    return NULL;
  }
  if (!run_cases_file(input_path, output_path)) {
    napi_throw_error(env, NULL, "runCases could not read or write the cases");
    return NULL;
  }
  if (getenv("MAKEFUN_NO_FAST_EXIT") == NULL) _Exit(0);
  napi_value result;
  if (napi_get_undefined(env, &result) != napi_ok) return NULL;
  return result;
}

NAPI_MODULE_INIT() {
  napi_value fn;
  napi_value fast;
  napi_value cases;
  if (napi_create_function(env, "diffPatch", NAPI_AUTO_LENGTH, native_patch, NULL, &fn) != napi_ok ||
      napi_set_named_property(env, exports, "diffPatch", fn) != napi_ok ||
      napi_create_function(
          env,
          "diffPatchFast",
          NAPI_AUTO_LENGTH,
          native_patch_fast,
          NULL,
          &fast) != napi_ok ||
      napi_set_named_property(env, exports, "diffPatchFast", fast) != napi_ok ||
      napi_create_function(
          env,
          "runCases",
          NAPI_AUTO_LENGTH,
          native_run_cases,
          NULL,
          &cases) != napi_ok ||
      napi_set_named_property(env, exports, "runCases", cases) != napi_ok) {
    napi_throw_error(env, NULL, "could not initialize the diff module");
    return NULL;
  }
  return exports;
}
