// Instance root setup: <root>/norns/{lua,resources} link to the vendored norns
// tree and <root>/norns/matronrc.lua is copied from it, so weaver.c and
// config.c load them from the root unchanged.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// repo is the morns checkout holding third_party/norns. Returns 0 or -1.
int morns_root_setup(const char* root, const char* repo);

#ifdef __cplusplus
}
#endif
