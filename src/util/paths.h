#ifndef UTIL_PATHS_H
#define UTIL_PATHS_H

#include <string>

#include <util/aliases.h>

// Path input handling shared by every file tool (Pi v1.5.0:
// coding-agent/src/core/tools/path-utils.ts on top of normalizePath /
// resolvePath in coding-agent/src/utils/paths.ts).
//
// Models send paths the way a user would type them: "~/x", "@src/main.cpp"
// (the CLI's @file syntax), or with a non-breaking space pasted from a
// screenshot name.  These helpers turn that into the path to open.  Paths are
// UTF-8 strings throughout; nothing here touches the filesystem except
// resolve_read_path.
//
// TODO(M5): every function below is a stub (see paths.cpp); the contracts here
// are what test/util/paths_test.cpp checks.

namespace pi::util {

// The user's home directory: $HOME, else getpwuid(getuid())->pw_dir, else "".
str home_dir();

// Pi's expandPath (normalizePath with normalizeUnicodeSpaces and
// stripAtPrefix), in this order:
//  1. every Unicode space U+00A0, U+2000–U+200A, U+202F, U+205F, U+3000
//     becomes an ASCII space
//  2. one leading '@' is stripped
//  3. "~" alone → home; a leading "~/" → home joined with the rest
//     ("~user" is left alone)
//  4. a "file://" URL becomes its path (percent-decoded)
// `home` defaults to home_dir(); tests pass one.
str expand_path(strv path, opt<strv> home = s::nullopt);

// Pi's resolveToCwd: expand_path(path), then an absolute result is normalized
// lexically ("." and ".." collapsed, no trailing '/', like Node's
// path.resolve); a relative one is joined onto `cwd` first.  Symlinks are not
// resolved.
str resolve_to_cwd(strv path, strv cwd, opt<strv> home = s::nullopt);

// Pi's resolveReadPath: resolve_to_cwd(path, cwd); if no file exists there, try
// these macOS screenshot spellings in order and return the first that exists:
//  1. " AM." / " PM." (case-insensitive) with the space replaced by U+202F
//  2. the whole path in Unicode NFD (macOS stores names decomposed)
//  3. every "'" replaced by U+2019
//  4. NFD and U+2019 together
// If none exists, the plain resolved path (so the caller's "not found" error
// names what the model asked for).
//
// NFD needs a decomposition table: until util/utf8 has one, step 2 and 4 may
// return their input unchanged (only the U+202F and U+2019 variants are tested).
str resolve_read_path(strv path, strv cwd, opt<strv> home = s::nullopt);

}  // namespace pi::util

#endif  // UTIL_PATHS_H
