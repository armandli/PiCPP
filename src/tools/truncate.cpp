#include <tools/truncate.h>

namespace pi::tools {

// TODO(M5): implement (see header).

str format_size(int64_t bytes) {
  (void)bytes;
  return {};
}

TruncationResult truncate_head(strv content, TruncationOptions options) {
  (void)content; (void)options;
  return {};
}

TruncationResult truncate_tail(strv content, TruncationOptions options) {
  (void)content; (void)options;
  return {};
}

TruncatedLine truncate_line(strv line, int64_t max_chars) {
  (void)max_chars;
  return {str(line), false};
}

json::Value encode(const TruncationResult& result) {
  (void)result;
  return json::object_value();
}

}  // namespace pi::tools
