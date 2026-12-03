// [Vita] Force-included in every translation unit of the Vita build.
// GCC 15 and newlib no longer pull these in transitively, and the upstream
// sources were written against glibc, which did.
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>
#ifdef __cplusplus
#include <stdexcept>
#include <cstdint>
#include <cstring>
#endif
#include <limits.h>
#include <sys/syslimits.h>
#include <sys/wait.h>
