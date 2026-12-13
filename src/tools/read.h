#ifndef TOOLS_READ_H
#define TOOLS_READ_H

#include <cstdint>
#include <expected>
#include <string>

#include <agent/tool.h>
#include <json/value.h>
#include <util/aliases.h>
#include <util/cancel.h>

// The `read` tool (Pi v1.5.0: coding-agent/src/core/tools/read.ts).  Text
// files only for now: Pi also sends jpg / png / gif / webp / bmp as image
// attachments (detected by magic bytes) and resizes them; that arrives with
// images in M16, until then an image is read as (garbled) text.
//
// TODO(M5): every function below is a stub (see read.cpp); the contracts here
// are what test/tools/read_test.cpp checks.

namespace pi::tools {

struct ReadArgs {
  str          path;
  opt<int64_t> offset;  // 1-indexed first line
  opt<int64_t> limit;   // max lines

  bool operator==(const ReadArgs&) const = default;
};

// Pi's readSchema:
//   {"type":"object","properties":{
//      "path":  {"type":"string","description":"Path to the file to read (relative or absolute)"},
//      "offset":{"type":"number","description":"Line number to start reading from (1-indexed)"},
//      "limit": {"type":"number","description":"Maximum number of lines to read"}},
//    "required":["path"]}
// (keys in this order; no "additionalProperties", as Pi's Type.Object omits it).
json::Value read_tool_schema();

// "Read the contents of a file. Supports text files and images (jpg, png, gif,
// webp, bmp). Images are sent as attachments. For text files, output is
// truncated to 2000 lines or 50KB (whichever is hit first). Use offset/limit
// for large files. When you need the full file, continue with offset until
// complete."  (Pi's text, verbatim: the model is told about images even
// though M5 can't send them yet, as in Pi.)
str read_tool_description();

// Arguments (already validated against read_tool_schema) → ReadArgs.  Numbers
// may arrive as Double ("number" in the schema); they are truncated to int64.
ReadArgs parse_read_args(const json::Value& args);

// What `read` does, without the AgentTool wrapper.  Errors are the error
// result's text.
//  - cancel already cancelled → "Operation aborted"
//  - the file is util::resolve_read_path(args.path, cwd); missing or
//    unreadable → "ENOENT: no such file or directory, access '<resolved>'"
//    (Node's message, which Pi passes through)
//  - text = the file's bytes, invalid UTF-8 replaced by U+FFFD; lines = text
//    split on '\n' (so a trailing '\n' gives a last empty line, and an empty
//    file is one empty line: Pi counts this way here, unlike truncate_head)
//  - start = offset ? max(0, offset - 1) : 0; start >= lines →
//    "Offset <offset> is beyond end of file (<lines> lines total)"
//  - selected = limit ? lines[start, min(start + limit, lines)) : lines[start..],
//    joined with '\n'; t = truncate_head(selected)
//  - output (D = start + 1 is the first line's number, T = total lines):
//      t.first_line_exceeds_limit →
//        "[Line D is <format_size(bytes of that line)>, exceeds 50.0KB limit.
//         Use bash: sed -n 'Dp' <args.path> | head -c 51200]"   (one line)
//      t.truncated, by lines → t.content +
//        "\n\n[Showing lines D-E of T. Use offset=E+1 to continue.]"
//        with E = D + t.output_lines - 1
//      t.truncated, by bytes → t.content +
//        "\n\n[Showing lines D-E of T (50.0KB limit). Use offset=E+1 to continue.]"
//      limit stopped early (start + limit < T) → t.content +
//        "\n\n[<T - (start + limit)> more lines in file. Use offset=<start + limit + 1> to continue.]"
//      else t.content
//  - details: {"truncation": encode(t)} when t.truncated, else null
s::expected<agent::ToolResult, str> read_file(const ReadArgs& args, strv cwd, util::CancelToken cancel);

// The AgentTool: name "read", label "read", read_tool_description(),
// read_tool_schema(); execute = parse_read_args + read_file, an error thrown
// as std::runtime_error(message) (the loop turns it into the error result, as
// in Pi).
agent::AgentTool make_read_tool(str cwd);

}  // namespace pi::tools

#endif  // TOOLS_READ_H
