// [Vita] There is no dynamic loader for homebrew. Everything the engine
// would dlopen() is linked statically, so these always fail cleanly.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#define RTLD_LAZY   0x0001
#define RTLD_NOW    0x0002
#define RTLD_GLOBAL 0x0100
#define RTLD_LOCAL  0
static inline void *dlopen(const char *file, int mode) { (void)file; (void)mode; return 0; }
static inline void *dlsym(void *handle, const char *name) { (void)handle; (void)name; return 0; }
static inline int dlclose(void *handle) { (void)handle; return 0; }
static inline const char *dlerror(void) { return "dynamic loading is not available on the PS Vita"; }
#ifdef __cplusplus
}
#endif
