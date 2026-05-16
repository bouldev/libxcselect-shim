#ifndef __LIBXCRUN__
#define __LIBXCRUN__
#include <stdbool.h>
#include <unistd.h>
#include <Block.h>
#include <stdarg.h>
#include <TargetConditionals.h>

#define XC_EXPORT __attribute__((visibility("default")))
#define XC_HIDDEN __attribute__((visibility("hidden")))

#define XCRUN_VER "67"
#ifndef ENABLE_CONFIG
#define ENABLE_CONFIG 0
#endif
#ifndef ENABLE_PLATFORM_EXTENSIONS
#define ENABLE_PLATFORM_EXTENSIONS 1
#endif

XC_EXPORT char *xcrun_get_version(void);
XC_EXPORT void xcrun_iter_manpaths(char *devpath, const char *sdkname, void (^iterator_block)(const char *path));
XC_EXPORT int xcrun_main(char *tool_name, int argc, char *argv[], char *devdir);
XC_EXPORT void *xcrun_set_unknown_utility_handler(const void *block_invoke);

XC_HIDDEN int xcrun_main2(char *tool_name, int argc, char *argv[], char *devdir);
XC_HIDDEN bool util_get_bool_from_environment(const char *env);
XC_HIDDEN char *path_clean_copy(char *path);
XC_HIDDEN char *msprintf(char *fmt, ...);

#endif
