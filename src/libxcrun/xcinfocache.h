#ifndef LIBXCRUN_XCINFOCACHE_H
#define LIBXCRUN_XCINFOCACHE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

struct diskstrmap_cache_header {
	char magic[4];
	uint32_t entry_count;
	long strtab_size;
};

struct diskstrmap_entry {
	long key_offset;
	long value_offset;
};

struct diskstrmap_cache {
	struct diskstrmap_cache_header header;
	struct diskstrmap_entry entries[];
};

struct diskstrmap {
	char *path;
	char *log_path;
	struct diskstrmap_cache *contents;
	FILE *log_file;
};

struct xcinfocache {
	char *cache_path;                   /* +0x00 */
	struct diskstrmap *db;             /* +0x08 */
	bool verbose;                      /* +0x10 */
	bool reset_cache;                  /* +0x11 */
	bool skip_cache;                   /* +0x12 */
	char _pad13[5];
	char *developer_dir;               /* +0x18 */
	bool was_cltools;                  /* +0x20 */
	char _pad21[7];
	char *path_of_xcodebuild;          /* +0x28 */
	char *sdkroot;                     /* +0x30 */
	bool sdkroot_set;                  /* +0x38 */
	bool sdkroot_resolved;             /* +0x39 */
	char _pad3a[6];
	char *toolchains;                  /* +0x40 */
	char *developer_usr_path;          /* +0x48 */
	char *external_toolchains_dir;     /* +0x50 */
	char *xcode_overriding_sdks_dir;   /* +0x58 */
	char *built_products_dir_paths;    /* +0x60 */
	char *platform_path;               /* +0x68 */
	char *toolchain_search_paths;      /* +0x70 */
	char *sdk_search_paths;            /* +0x78 */
	char *makefiles_path;
	char *profile;
	char *requested_sdkroot;
	char *requested_toolchains;
};

typedef void (^xcrun_manpath_iterator_t)(const char *path);

char *cltools_lookup_boot_system_sdk(const char *developer_dir);
char *cltools_lookup_sdk_by_key(const char *developer_dir, char *sdk_key);
char *cltools_search_for_utility(const char *developer_dir, const char *tool_name);

struct xcinfocache *xcinfocache_create(const char *developer_dir);
void xcinfocache_note_variables(struct xcinfocache *cache);
int xcinfocache_open_cache(struct xcinfocache *cache, bool debug_log, bool was_xcode_utility, bool check_license);
void xcinfocache_free(struct xcinfocache *cache);
bool xcinfocache_get_reset_cache(struct xcinfocache *cache);
bool xcinfocache_is_xcode_utility(const char *tool_name);
void xcinfocache_set_reset_cache(struct xcinfocache *cache, bool reset_cache);
void xcinfocache_set_skip_cache(struct xcinfocache *cache, bool skip_cache);
void xcinfocache_set_profile(struct xcinfocache *cache, const char *profile);
void xcinfocache_set_sdkroot(struct xcinfocache *cache, const char *sdkroot);
void xcinfocache_set_toolchains(struct xcinfocache *cache, const char *toolchains);
void xcinfocache_set_verbose(struct xcinfocache *cache, bool verbose);
char *xcinfocache_lookup_sdk_property(struct xcinfocache *cache, const char *property_name);
char *xcinfocache_resolve_sdkroot(struct xcinfocache *cache, const char *tool_name, bool is_override_stub);

struct diskstrmap *diskstrmap_open(char *path, bool reset_cache, bool debug_log);
char *diskstrmap_lookup(struct diskstrmap *map, char *key);
void diskstrmap_insert(struct diskstrmap *map, char *key, const char *value);
struct diskstrmap_cache *cache_data__map_and_validate(char *path, bool reset_cache, bool *created_new);

#endif
