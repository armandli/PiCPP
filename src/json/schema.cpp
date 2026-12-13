#include <json/schema.h>

namespace pi::json {

// TODO(M5): implement (see header).

Value coerce(const Value& schema, const Value& value) {
  (void)schema;
  return value;
}

vec<SchemaError> validate(const Value& schema, const Value& value) {
  (void)schema; (void)value;
  return {};
}

s::expected<Value, vec<SchemaError>> coerce_and_validate(const Value& schema, const Value& value) {
  (void)schema;
  return value;
}

}  // namespace pi::json
