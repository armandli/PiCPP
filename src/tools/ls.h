#ifndef TOOLS_LS_H
#define TOOLS_LS_H

#include <cstdint>
#include <expected>
#include <string>

#include <agent/tool.h>
#include <json/value.h>
#include <util/aliases.h>
#include <util/cancel.h>

// The `ls` tool (Pi v1.5.0: coding-agent/src/core/tools/ls.ts).
//
// TODO(M5): every function below is a stub (see ls.cpp); the contracts here
// are what test/tools/ls_test.cpp checks.

namespace pi::tools {

inline constexpr int64_t LS_DEFAULT_LIMIT = 500;

struct LsArgs {
  opt<str>     path;   // default "."
  opt<int64_t> limit;  // default LS_DEFAULT_LIMIT

  bool operator==(const LsArgs&) const = default;
};

// Pi's lsSchema:
//   {"type":"object","properties":{
//      "path": {"type":"string","description":"Directory to list (default: current directory)"},
//      "limit":{"type":"number","description":"Maximum number of entries to return (default: 500)"}}}
// (no "required"; no "additionalProperties").
json::Value ls_tool_schema();

// "List directory contents. Returns entries sorted alphabetically, with '/'
// suffix for directories. Includes dotfiles. Output is truncated to 500
// entries or 50KB (whichever is hit first)."  (Pi's text, verbatim.)
str ls_tool_description();

// Validated arguments → LsArgs (a Double limit is truncated to int64).
LsArgs parse_ls_args(const json::Value& args);

// What `ls` does, without the AgentTool wrapper.  Errors are the error
// result's text.
//  - cancel already cancelled → "Operation aborted"
//  - dir = util::resolve_to_cwd(path or ".", cwd)
//    missing → "Path not found: <dir>"; not a directory → "Not a directory: <dir>";
//    unreadable → "Cannot read directory: <reason>"
//  - entries (dotfiles included, no "." / "..") sorted by their lowercased
//    names (ASCII lowercase, then byte order; Pi uses localeCompare, which
//    differs only for non-ASCII names: a documented divergence); directories
//    (following symlinks) get a '/' suffix; entries that can't be stat'ed are skipped
//  - at most `limit` entries; no entries → "(empty directory)", details null
//  - output = entries joined with '\n', then t = truncate_head(output,
//    {max_lines = INT64_MAX}); notices, joined with ". " inside one
//    "\n\n[...]" suffix:
//      more entries than limit → "<limit> entries limit reached. Use limit=<2*limit> for more"
//      t.truncated            → "50.0KB limit reached"
//  - details: an object with "entryLimitReached": <limit> and/or
//    "truncation": encode(t) when those happened, else null
s::expected<agent::ToolResult, str> list_directory(const LsArgs& args, strv cwd, util::CancelToken cancel);

// The AgentTool: name "ls", label "ls", ls_tool_description(),
// ls_tool_schema(); execute = parse_ls_args + list_directory, errors thrown
// as std::runtime_error(message).
agent::AgentTool make_ls_tool(str cwd);

}  // namespace pi::tools

#endif  // TOOLS_LS_H
