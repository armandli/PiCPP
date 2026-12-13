# Deliberate divergences from Pi

PiCPP aims to behave like Pi v1.5.0 (`TODO.md` §0.1). This file lists each place where it **intentionally** does
something different, with the reason. The M19 parity suite compares against Pi, and this list is what it excuses.

**What belongs here.** A behaviour a user, a model, or a session file could observe, which differs from Pi on
purpose and stays that way.

**What doesn't.**
- Gaps that a later milestone will close, such as parallel tools before M8 or images in `read` before M16. Those
  are tracked by `TODO(Mx)` markers and in `TODO.md`.
- C++ idioms that change nothing observable, such as `CancelToken` for `AbortSignal` (`TODO.md` §0.4).

**Adding one.**
1. Say so in the header comment next to the contract, including the word "divergence", so that
   `grep -rn divergence src` finds the code side.
2. Add a row below, in the section for its module. If the divergence is only planned, add it to *Planned* instead.
3. If a test pins the divergent behaviour, name the test in the row.

---

## Scope

| Area | Pi | PiCPP | Reason |
|------|----|-------|--------|
| Extensions | TypeScript/JavaScript extensions, loaded with jiti; `npm:` package sources | A native C++ extension API with the same capabilities (M17); the popular extensions are reimplemented in C++ (M18). Packages that only carry skills, prompts or themes work unchanged | No JS runtime in a C++ binary (`TODO.md` §0.3) |
| Not ported | — | Everything `TODO.md` §0.3 lists under *Not ported*: telemetry, bug-report upload, Radius share, self-update, the Bun build, Windows-only code, and the packages the coding agent doesn't depend on | Pi's own services and distribution, or out of scope |

## json

| Behaviour | Pi | PiCPP | Reason | Where |
|-----------|----|-------|--------|-------|
| Integral doubles in output | `JSON.stringify(1.0)` is `1`: JS has one number type | `1.0`. `to_json` and `to_json_pretty` keep the decimal point | `json::Value` tells integers from doubles, and the text has to parse back to the same kind | `src/json/write.h`; `ToJsonPretty.IntegralDoublesKeepTheirDecimalPoint` |
| Incomplete literals while streaming arguments | partial-json's `Allow.ALL` completes `{"a":tr` to `{"a":true}` | The member is dropped: `{}` | Guessing the rest of a literal isn't worth it; the value is used only for display, and the final arguments are parsed in full | `src/json/partial.h` (`parse_streaming_json`) |
| `anyOf` / `oneOf` validation errors | The errors of the branch that came closest, falling back to a generic message | Always the generic message: `matches no alternative` / `matches more than one alternative` | Picking the "closest" branch is a heuristic the built-in tool schemas don't need | `src/json/schema.h` (`validate`) |

## ai

| Behaviour | Pi | PiCPP | Reason | Where |
|-----------|----|-------|--------|-------|
| Streaming events and the partial message | Every event carries a copy of the partial `AssistantMessage` | Events carry only `content_index` and the delta. Rebuild the message with `StreamBuilder::message()` or `MessageAccumulator`, or take it from the terminal event | Copying the whole message on every delta is quadratic in its length | `src/ai/events.h` |

## tools

| Behaviour | Pi | PiCPP | Reason | Where |
|-----------|----|-------|--------|-------|
| `ls` sort order | `localeCompare` on the lowercased names | ASCII-lowercase, then byte order | No dependency on the C++ locale. The result differs only for non-ASCII names | `src/tools/ls.h` (`list_directory`) |

## Planned

These are written into `TODO.md` as divergences, but not built yet. When one is built, move it to its module's
section above.

| Milestone | Behaviour | Reason |
|-----------|-----------|--------|
| M13 | `rg`/`fd` may be required on `PATH` instead of downloaded on first use (`utils/tools-manager.ts`), if the download isn't ported | No downloading binaries at runtime |
| M15 | Optional native Ollama provider (`/api/chat` over NDJSON), next to the OpenAI-compatible one | Lets PiCPP set `options.num_ctx`, which the OpenAI-compatible endpoint can't |
| M17 | `/reload` picks up a *rebuilt* extension library by `dlopen`ing a copy at a unique temporary path; the old copy stays mapped | A native library can't be unloaded safely while code from it may still be referenced; reloading code is for development only |
