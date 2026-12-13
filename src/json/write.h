#ifndef JSON_WRITE_H
#define JSON_WRITE_H

#include <string>

#include <json/value.h>
#include <util/aliases.h>

namespace pi::json {

// Serialize v to compact JSON.
// String values are escaped per RFC 8259: \", \\, \/, \b, \f, \n, \r, \t,
// and \uXXXX for control characters U+0000–U+001F.
// Code points above U+007F are written as UTF-8 (not escaped).
// Doubles use std::to_chars for shortest round-trip representation; integral
// doubles get a trailing ".0" (0.0 -> "0.0") so they parse back as doubles.
// NaN, +Infinity and -Infinity have no JSON representation and are written as
// null, matching JavaScript's JSON.stringify.
str to_json(const Value& v);

// JSON.stringify(v, null, indent): the same escaping and number rules as
// to_json (so integral doubles keep ".0", unlike JSON.stringify: a documented
// divergence), with each array element / object member on its own line, indented
// `indent` spaces per level, and ": " after keys.  Empty arrays / objects stay
// "[]" / "{}".  Used for "Received arguments:" in validation errors.
//
// TODO(M5): stub in write.cpp (returns to_json(v)); tested in
// test/json/write_pretty_test.cpp.
str to_json_pretty(const Value& v, int indent = 2);

}  // namespace pi::json

#endif  // JSON_WRITE_H
