#include <util/paths.h>

namespace pi::util {

// TODO(M5): implement (see header).

str home_dir() {
  return {};
}

str expand_path(strv path, opt<strv> home) {
  (void)home;
  return str(path);
}

str resolve_to_cwd(strv path, strv cwd, opt<strv> home) {
  (void)cwd; (void)home;
  return str(path);
}

str resolve_read_path(strv path, strv cwd, opt<strv> home) {
  (void)cwd; (void)home;
  return str(path);
}

}  // namespace pi::util
