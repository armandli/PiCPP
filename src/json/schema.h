#ifndef JSON_SCHEMA_H
#define JSON_SCHEMA_H

#include <expected>
#include <string>
#include <vector>

#include <json/value.h>
#include <util/aliases.h>

// Tool-argument validation against a JSON Schema, with coercion first (Pi
// v1.5.0: pi-schema's CoercingValidator.parse, schema/src/{coerce,explain}.ts,
// called from ai/src/utils/validation.ts).
//
// Models are sloppy: they send "42" for a number, a lone value where an array
// is expected, or null for an optional field they mean to omit.  Pi coerces
// those towards the schema, then checks.  This is a subset of pi-schema, enough
// for Pi's built-in tools and typical extension tools:
//
//   type (a string or an array of strings: "object", "array", "string",
//         "number", "integer", "boolean", "null"),
//   properties, required, additionalProperties (false or a schema),
//   items (a schema), enum, const, minimum, maximum,
//   anyOf / oneOf (coercion: a value some branch already accepts stays as
//   it is; else the first branch whose coerced value that branch accepts)
//
// Other keywords are ignored (they pass).  $ref, patternProperties, formats,
// and TypeBox's full conversion table (pass 2 of coerce.ts) come later if a
// tool needs them.
//
// TODO(M5): every function below is a stub (see schema.cpp); the contracts here
// are what test/json/schema_test.cpp checks.

namespace pi::json {

// One failing keyword (Pi: pi-schema's ValidationError).
struct SchemaError {
  str path;     // JSON Pointer: "" for the root, "/edits/0/oldText", "~" → "~0", "/" → "~1"
  str keyword;  // "type", "required", "enum", ...
  str message;  // pi-schema's text, below

  bool operator==(const SchemaError&) const = default;
};

// Coerce `value` towards `schema` (never fails; what can't be coerced is left
// for validate() to report).  Applied recursively through properties /
// additionalProperties / items / anyOf / oneOf, in two passes like pi-schema:
//
//  1. optional nulls: a null member of an object that is NOT in `required` and
//     whose schema doesn't allow null is removed, as if omitted
//  2. by type, when the value doesn't already match any of the schema's types,
//     trying the types in order and keeping the first conversion that matches:
//       number:  numeric string (trimmed, non-empty, finite) → number;
//                true/false → 1/0; null → 0
//       integer: as number, but only when the result is integral
//                ("3.5" stays "3.5" and fails)
//       boolean: "true"/1 → true, "false"/0 → false, null → false
//       string:  number / boolean → its JSON text (1 → "1", true → "true");
//                null → ""
//       null:    "" / 0 / false → null
//       array:   any non-array value → a one-item array [value] (then its item
//                is coerced by `items`)
//  numbers parsed from strings are Int when integral, else Double ("5" → 5,
//  "2.5" → 2.5).
Value coerce(const Value& schema, const Value& value);

// Check `value` against `schema`; one SchemaError per failing keyword, in
// schema order (type before the rest; required before properties; properties
// in the schema's order, then additionalProperties).  Empty = valid.
//
// Messages (pi-schema's explain.ts):
//   type                 "expected <t1> or <t2>, got <actual>"   actual is null,
//                        array, integer (integral number), number, string,
//                        boolean, object.  "integer" satisfies "number".
//   required             "missing", reported at the missing member's path
//   additionalProperties "unknown field", at the extra member's path
//   enum                 "expected one of <compact JSON of the enum array>"
//   const                "expected <compact JSON of const>"
//   minimum / maximum    "expected >= <n>" / "expected <= <n>"
//   anyOf / oneOf        "matches no alternative"; oneOf matched by more
//                        than one branch: "matches more than one alternative".
//                        (Pi reports the closest branch's own errors instead
//                        and falls back to this text: a documented divergence)
// A value of the wrong type gets only its type error (no keyword below it is
// checked).
vec<SchemaError> validate(const Value& schema, const Value& value);

// pi-schema's parse(): coerce, then validate.  The coerced value when valid,
// else the errors of the coerced value.
s::expected<Value, vec<SchemaError>> coerce_and_validate(const Value& schema, const Value& value);

}  // namespace pi::json

#endif  // JSON_SCHEMA_H
