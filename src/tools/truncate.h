#ifndef TOOLS_TRUNCATE_H
#define TOOLS_TRUNCATE_H

#include <cstddef>
#include <cstdint>
#include <string>

#include <json/value.h>
#include <util/aliases.h>

// Output truncation shared by the tools (Pi v1.5.0:
// coding-agent/src/core/tools/truncate.ts).  Two independent limits, whichever
// is hit first wins: lines (default 2000) and bytes (default 50 KB).  Sizes are
// UTF-8 bytes; lines are split on '\n' only.
//
// TODO(M5): every function below is a stub (see truncate.cpp); the contracts
// here are what test/tools/truncate_test.cpp checks.

namespace pi::tools {

inline constexpr int64_t DEFAULT_MAX_LINES    = 2000;
inline constexpr int64_t DEFAULT_MAX_BYTES    = 50 * 1024;
inline constexpr int64_t GREP_MAX_LINE_LENGTH = 500;  // chars per grep match line (M13)

enum class TruncatedBy : uint8_t {
  none,
  lines,
  bytes,
};

// Pi: TruncationResult (same fields, same meaning).
struct TruncationResult {
  str         content;
  bool        truncated = false;
  TruncatedBy truncated_by = TruncatedBy::none;
  int64_t     total_lines = 0;
  int64_t     total_bytes = 0;
  int64_t     output_lines = 0;  // complete lines in `content`
  int64_t     output_bytes = 0;
  bool        last_line_partial = false;         // truncate_tail only
  bool        first_line_exceeds_limit = false;  // truncate_head only
  int64_t     max_lines = DEFAULT_MAX_LINES;
  int64_t     max_bytes = DEFAULT_MAX_BYTES;

  bool operator==(const TruncationResult&) const = default;
};

struct TruncationOptions {
  int64_t max_lines = DEFAULT_MAX_LINES;
  int64_t max_bytes = DEFAULT_MAX_BYTES;
};

// Pi's formatSize: < 1024 → "<n>B"; < 1 MiB → "<n/1024 to 1 decimal>KB";
// else "<n/1048576 to 1 decimal>MB".  51200 → "50.0KB", 1536 → "1.5KB".
str format_size(int64_t bytes);

// Pi's truncateHead: keep the first lines (file reads).
//  - line counting: "" has 0 lines; a trailing '\n' doesn't start another line
//  - within both limits → content unchanged, truncated = false, by = none,
//    output_* = total_*
//  - else, if the first line alone is longer than max_bytes → content "",
//    by = bytes, output 0/0, first_line_exceeds_limit = true
//  - else keep whole lines while (bytes so far + line + 1 for the '\n' joining
//    it to the previous one) <= max_bytes and lines < max_lines; by = bytes if
//    the byte limit stopped it, else lines (also lines when both are hit
//    exactly).  content = the kept lines joined with '\n' (no trailing '\n');
//    output_bytes = its size.  Never a partial line
TruncationResult truncate_head(strv content, TruncationOptions options = {});

// Pi's truncateTail: keep the last lines (bash output, M6).  Same counting and
// limits, walking from the end.  If even the last line is too big, keep its
// final max_bytes bytes (moved forward to a UTF-8 character boundary) and set
// last_line_partial.
TruncationResult truncate_tail(strv content, TruncationOptions options = {});

// Pi's truncateLine: a line longer than max_chars characters (code points)
// becomes its first max_chars characters + "... [truncated]".
struct TruncatedLine {
  str  text;
  bool was_truncated = false;

  bool operator==(const TruncatedLine&) const = default;
};
TruncatedLine truncate_line(strv line, int64_t max_chars = GREP_MAX_LINE_LENGTH);

// A TruncationResult as Pi's JSON (tool `details`):
//   {"content","truncated","truncatedBy" ("lines" | "bytes" | null),
//    "totalLines","totalBytes","outputLines","outputBytes","lastLinePartial",
//    "firstLineExceedsLimit","maxLines","maxBytes"}
json::Value encode(const TruncationResult& result);

}  // namespace pi::tools

#endif  // TOOLS_TRUNCATE_H
