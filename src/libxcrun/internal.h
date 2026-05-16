#ifndef LIBXCRUN_INTERNAL_H
#define LIBXCRUN_INTERNAL_H

#include <CoreFoundation/CoreFoundation.h>
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/param.h>
#include <dirent.h>
#include <stdarg.h>
#include <dispatch/dispatch.h>
#include <mach-o/fat.h>

#include <xcrun.h>
#include <xcselect_config_internal.h>
#include "xcinfocache.h"
#include "../toolshim/toolshim.h"

/* Captured byref storage used by inline blocks in xcrun_main2. */
struct block_byref_char_ptr {
	void *isa;
	struct block_byref_char_ptr *forwarding;
	int flags;
	int size;
	char *value;
};

/* Captured byref storage used by inline blocks in xcrun_main2. */
struct block_byref_size_t {
	void *isa;
	struct block_byref_size_t *forwarding;
	int flags;
	int size;
	size_t value;
};

CFURLRef create_url_with_path_relative_to_base(const CFStringRef path, Boolean is_directory, char *base_path);
CFPropertyListRef read_property_list(CFURLRef file_url);
void error_for_file(const char *fmt, CFURLRef url, CFErrorRef error);
XC_HIDDEN const char *_cltools_lookup_property_in_path(const char *sdk_path, const char *plist_name, const char *key, const char *subkey);

void PrintUsageAndExit(int ret) __attribute__((noreturn));
void note(const char *fmt, ...);
int diagnostic(const char *prefix, const char *fmt, va_list ap);
void warning(const char *fmt, ...);
void error(const char *fmt, ...);
int syserror(const char *fmt, ...);

bool strstartswith(const char *str, const char *prefix);
bool strendswith(const char *str, const char *suffix);
bool path_is_executable_file(char *path);
char *path_clean_copy(char *path);
void path_append(char *path, const char *suffix);
char *path_escape_shell_copy(char *path);
char *msprintf(char *fmt, ...);
char *util_find_executable_in_paths_string(const char *tool_name, char *path_string);
bool util_get_bool_from_environment(const char *env);
void append_env(const char *name, const char *suffix);
void xcrun_call_manpath_iter_with_prefix(const char *prefix, void *iterator_block);

bool is_path_xcrun_shim(char *path);
bool sdk_version_is_gt(const char *lhs, const char *rhs);
long diskstrmap__lookup_slot(struct diskstrmap_cache *cache, char *key);
bool extract_toolchain_signature(char *resolved_path, char *signature_out, char *cache_key_out);
char *platform_extension_search_for_utility(struct xcinfocache *cache, const char *tool_name);
#if ENABLE_PLATFORM_EXTENSIONS
char *xcrun_resolve_host_sdk_path(char *developer_dir, const char *sdk_name);
char *platform_extension_rule_exec_for_utility(struct xcinfocache *cache, const char *tool_name);
size_t platform_extension_rule_append_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out);
size_t platform_extension_rule_remove_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out);
size_t platform_extension_rule_prepend_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out);
size_t platform_extension_rule_env_for_utility(struct xcinfocache *cache, const char *tool_name, char ***entries_out);
#endif
const struct mach_header *dyld_image_header_containing_address(const void *address);
XC_HIDDEN int parse_macho_iterate_slices_fd(int fd, const char *path, int (^iterator)(const struct fat_arch *fat_arch, const void *mh));
void dyld_get_image_versions(const void *mh, void (^iterator)(int platform, uint32_t minos, uint32_t sdk));

#endif
