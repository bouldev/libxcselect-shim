#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "internal.h"

extern char **environ;
extern char *fparseln(FILE *stream, size_t *len, size_t *linecap, const char delim[3], int flags);
extern const char *_cltools_lookup_property_in_path(const char *sdk_path, const char *plist_name, const char *key, const char *subkey);

static char *
xcinfocache_dup_or_empty(const char *value)
{
	if (value && *value) {
		return strdup(value);
	}
	return strdup("");
}

#if !TARGET_OS_OSX
static bool xcinfocache_non_osx_refresh_config_state(struct xcinfocache *cache);

static bool
xcinfocache_non_osx_append_config_path_list(char **joined, const char *key, char separator)
{
	char **values;
	size_t count;
	size_t total_length;
	size_t existing_length;
	size_t i;
	char *new_joined;

	count = xcselect_get_config_strings(key, &values);
	if (!count) {
		return true;
	}

	existing_length = (*joined && **joined) ? strlen(*joined) : 0;
	total_length = existing_length + 1;
	for (i = 0; i < count; i++) {
		if (values[i] && *values[i]) {
			total_length += strlen(values[i]) + 1;
		}
	}

	new_joined = calloc(total_length, 1);
	if (!new_joined) {
		free(values);
		return false;
	}
	if (*joined && **joined) {
		strlcpy(new_joined, *joined, total_length);
	}
	for (i = 0; i < count; i++) {
		if (!values[i] || !*values[i]) {
			continue;
		}
		if (*new_joined) {
			char separator_string[2];

			separator_string[0] = separator;
			separator_string[1] = '\0';
			strlcat(new_joined, separator_string, total_length);
		}
		strlcat(new_joined, values[i], total_length);
	}

	if (*joined && **joined) {
		free(*joined);
	}
	*joined = new_joined;
	free(values);
	return true;
}

static char *
xcinfocache_non_osx_lookup_sdk_in_dir(const char *sdk_dir, const char *sdk_key)
{
	struct dirent **entries;
	int count;
	int i;
	char *best_path;
	char *best_version;

	count = scandir(sdk_dir, &entries, NULL, alphasort);
	if (count <= 0) {
		if (count >= 0) {
			free(entries);
		}
		return NULL;
	}

	best_path = NULL;
	best_version = NULL;
	for (i = 0; i != count; ++i) {
		char *sdk_path;
		char *settings_path;
		const char *canonical;
		const char *build_name;
		const char *version;
		struct stat st;

		if (!strendswith(entries[i]->d_name, ".sdk")) {
			goto next;
		}

		sdk_path = msprintf("%s/%s", sdk_dir, entries[i]->d_name);
		settings_path = msprintf("%s/SDKSettings.plist", sdk_path);
		if (stat(settings_path, &st)) {
			free(settings_path);
			free(sdk_path);
			goto next;
		}
		free(settings_path);

		canonical = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "CanonicalName", NULL);
		if (!canonical) {
			free(sdk_path);
			goto next;
		}
		if (strcmp(canonical, sdk_key)) {
			build_name = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "CanonicalNameForBuildSettings", NULL);
			if (!build_name) {
				build_name = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "PLATFORM_NAME", "DefaultProperties");
			}
			if (!build_name || strcmp(build_name, sdk_key)) {
				free((void *)canonical);
				free((void *)build_name);
				free(sdk_path);
				goto next;
			}
			free((void *)build_name);
		}
		free((void *)canonical);

		version = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "Version", NULL);
		if (!best_path || (version && best_version && sdk_version_is_gt(version, best_version))) {
			free(best_path);
			free(best_version);
			best_path = sdk_path;
			best_version = version ? strdup(version) : NULL;
		} else {
			free(sdk_path);
		}
		free((void *)version);

next:
		free(entries[i]);
	}
	free(entries);
	free(best_version);
	return best_path;
}

static char *
xcinfocache_non_osx_lookup_sdk_in_paths(const char *search_paths, const char *sdk_key)
{
	const char *path_string;
	const char *segment_end;

	if (!search_paths || !*search_paths || !sdk_key || !*sdk_key) {
		return NULL;
	}

	path_string = search_paths;
	do {
		char *candidate;
		char *path_segment;

		segment_end = strchr(path_string, '|');
		if (segment_end) {
			path_segment = strndup(path_string, (size_t)(segment_end - path_string));
		} else {
			path_segment = strdup(path_string);
		}
		if (!path_segment) {
			return NULL;
		}
		if (*path_segment) {
			candidate = xcinfocache_non_osx_lookup_sdk_in_dir(path_segment, sdk_key);
			if (candidate) {
				free(path_segment);
				return candidate;
			}
		}
		free(path_segment);
		path_string = segment_end ? segment_end + 1 : NULL;
	} while (segment_end);

	return NULL;
}

static char *
xcinfocache_non_osx_collect_config_search_paths(struct xcinfocache *cache)
{
	char *joined;
	char profile_key[1024];
	char toolchain_key[1024];
	const char *profile_name;
	const char *toolchain_name;

	joined = NULL;
	profile_name = (cache->profile && *cache->profile) ? cache->profile : "default";
	toolchain_name = (cache->toolchains && *cache->toolchains) ? cache->toolchains : NULL;

	snprintf(profile_key, sizeof(profile_key), "profile:%s:sdk_search_path", profile_name);
	if (!xcinfocache_non_osx_append_config_path_list(&joined, profile_key, '|')) {
		return NULL;
	}
	if (toolchain_name) {
		snprintf(toolchain_key, sizeof(toolchain_key), "toolchain:%s:sdk_search_path", toolchain_name);
		if (!xcinfocache_non_osx_append_config_path_list(&joined, toolchain_key, '|')) {
			free(joined);
			return NULL;
		}
	}
	if (!xcinfocache_non_osx_append_config_path_list(&joined, "global:sdk_search_path", '|')) {
		free(joined);
		return NULL;
	}
	(void)cache;
	return joined;
}

static char *
xcinfocache_non_osx_collect_tool_search_paths(struct xcinfocache *cache)
{
	char *joined;
	char profile_key[1024];
	char toolchain_key[1024];
	const char *profile_name;
	const char *toolchain_name;

	profile_name = (cache->profile && *cache->profile) ? cache->profile : "default";
	toolchain_name = (cache->toolchains && *cache->toolchains) ? cache->toolchains : NULL;

	joined = strdup("");
	if (!joined) {
		return NULL;
	}

	snprintf(profile_key, sizeof(profile_key), "profile:%s:tool_search_path", profile_name);
	if (!xcinfocache_non_osx_append_config_path_list(&joined, profile_key, ':')) {
		free(joined);
		return NULL;
	}
	if (toolchain_name) {
		snprintf(toolchain_key, sizeof(toolchain_key), "toolchain:%s:tool_search_path", toolchain_name);
		if (!xcinfocache_non_osx_append_config_path_list(&joined, toolchain_key, ':')) {
			free(joined);
			return NULL;
		}
	}
	if (!xcinfocache_non_osx_append_config_path_list(&joined, "global:tool_search_path", ':')) {
		free(joined);
		return NULL;
	}
	if (cache->developer_usr_path && *cache->developer_usr_path) {
		if (*joined) {
			char *new_joined;
			size_t total_length;

			total_length = strlen(joined) + strlen(cache->developer_usr_path) + 2;
			new_joined = calloc(total_length, 1);
			if (!new_joined) {
				free(joined);
				return NULL;
			}
			strlcpy(new_joined, joined, total_length);
			strlcat(new_joined, ":", total_length);
			strlcat(new_joined, cache->developer_usr_path, total_length);
			free(joined);
			joined = new_joined;
		} else {
			free(joined);
			joined = strdup(cache->developer_usr_path);
			if (!joined) {
				return NULL;
			}
		}
	}
	return joined;
}

static bool
xcinfocache_non_osx_refresh_config_state(struct xcinfocache *cache)
{
	char *default_profile;
	char *default_toolchain;
	char *profile_name;
	char *effective_toolchains;
	char *toolchain_search_paths;
	char *sdk_search_paths;
	char *makefiles_path;
	char profile_key[1024];
	char *value;

#if !ENABLE_CONFIG
	(void)cache;
	return true;
#else
	default_profile = xcselect_get_config_string("global:default_profile");
	profile_name = xcinfocache_dup_or_empty(
	    (cache->profile && *cache->profile) ? cache->profile : (default_profile && *default_profile) ? default_profile : "default");
	if (!profile_name) {
		return false;
	}

	effective_toolchains = xcinfocache_dup_or_empty(cache->requested_toolchains);
	if (!effective_toolchains) {
		free(profile_name);
		return false;
	}
	if (!*effective_toolchains) {
		snprintf(profile_key, sizeof(profile_key), "profile:%s:toolchain", profile_name);
		value = xcselect_get_config_string(profile_key);
		if ((!value || !*value)) {
			value = xcselect_get_config_string("global:default_toolchain");
		}
		default_toolchain = xcinfocache_dup_or_empty(value);
		if (!default_toolchain) {
			free(profile_name);
			free(effective_toolchains);
			return false;
		}
		free(effective_toolchains);
		effective_toolchains = default_toolchain;
	}

	free(cache->profile);
	cache->profile = profile_name;
	free(cache->toolchains);
	cache->toolchains = effective_toolchains;

	toolchain_search_paths = xcinfocache_non_osx_collect_tool_search_paths(cache);
	if (!toolchain_search_paths) {
		toolchain_search_paths = xcinfocache_dup_or_empty(cache->developer_usr_path);
		if (!toolchain_search_paths) {
			return false;
		}
	}
	sdk_search_paths = xcinfocache_non_osx_collect_config_search_paths(cache);
	if (!sdk_search_paths) {
		sdk_search_paths = strdup("");
		if (!sdk_search_paths) {
			free(toolchain_search_paths);
			return false;
		}
	}
	value = xcselect_get_config_string("global:makefiles_dir");
	makefiles_path = xcinfocache_dup_or_empty((value && *value) ? value : "/usr/share/Makefiles");
	if (!makefiles_path) {
		free(toolchain_search_paths);
		free(sdk_search_paths);
		return false;
	}

	free(cache->toolchain_search_paths);
	cache->toolchain_search_paths = toolchain_search_paths;
	free(cache->sdk_search_paths);
	cache->sdk_search_paths = sdk_search_paths;
	free(cache->makefiles_path);
	cache->makefiles_path = makefiles_path;
	return true;
#endif
}

static bool
xcinfocache_non_osx_sdk_alias_matches(const char *section_name, const char *sdk_key)
{
	char alias_key[1024];
	char **aliases;
	size_t alias_count;
	size_t i;

	snprintf(alias_key, sizeof(alias_key), "sdk:%s:alias", section_name);
	alias_count = xcselect_get_config_strings(alias_key, &aliases);
	if (!alias_count) {
		return false;
	}
	for (i = 0; i < alias_count; i++) {
		bool match;

		match = aliases[i] && !strcmp(aliases[i], sdk_key);
		if (match) {
			free(aliases);
			return true;
		}
	}
	free(aliases);
	return false;
}

static char *
xcinfocache_non_osx_lookup_configured_sdk_path(const char *sdk_key)
{
	char **keys;
	size_t key_count;
	size_t i;

	keys = xcselect_get_config_keys_with_prefix("sdk:", &key_count);
	if (!keys) {
		return NULL;
	}
	for (i = 0; i < key_count; i++) {
		char *field;
		char section_name[512];
		char lookup_key[1024];
		char force_key[1024];
		char *configured_path;
		char *force_path_value;
		bool matched_by_alias;

		field = strstr(keys[i], ":path");
		if (!field) {
			free(keys[i]);
			continue;
		}
		snprintf(section_name, sizeof(section_name), "%.*s", (int)(field - keys[i] - 4), keys[i] + 4);
		matched_by_alias = strcmp(section_name, sdk_key) != 0;
		if (matched_by_alias && !xcinfocache_non_osx_sdk_alias_matches(section_name, sdk_key)) {
			free(keys[i]);
			continue;
		}
		if (matched_by_alias) {
			snprintf(force_key, sizeof(force_key), "sdk:%s:force_path", section_name);
			force_path_value = xcselect_get_config_string(force_key);
			if (!force_path_value || !xcselect_config_get_bool(force_path_value)) {
				free(keys[i]);
				continue;
			}
		}
		snprintf(lookup_key, sizeof(lookup_key), "sdk:%s:path", section_name);
		configured_path = xcselect_get_config_string(lookup_key);
		if (!configured_path || !*configured_path) {
			free(keys[i]);
			continue;
		}
		free(keys[i]);
		return strdup(configured_path);
	}
	free(keys);
	return NULL;
}

static char *
xcinfocache_non_osx_lookup_canonical_sdk_key(const char *sdk_key)
{
	char **keys;
	size_t key_count;
	size_t i;

	if (!sdk_key || !*sdk_key) {
		return NULL;
	}

	keys = xcselect_get_config_keys_with_prefix("sdk:", &key_count);
	if (!keys) {
		return NULL;
	}
	for (i = 0; i < key_count; i++) {
		char *field;
		char section_name[512];

		field = strstr(keys[i], ":path");
		if (!field) {
			free(keys[i]);
			continue;
		}
		snprintf(section_name, sizeof(section_name), "%.*s", (int)(field - keys[i] - 4), keys[i] + 4);
		if (!strcmp(section_name, sdk_key) || xcinfocache_non_osx_sdk_alias_matches(section_name, sdk_key)) {
			free(keys[i]);
			free(keys);
			return strdup(section_name);
		}
		free(keys[i]);
	}
	free(keys);
	return NULL;
}
#endif

bool
extract_toolchain_signature(char *resolved_path, char *signature_out, char *cache_key_out)
{
	char *toolchain;
	char *end;
	char toolchain_path[MAXPATHLEN];
	char toolchains_dir[MAXPATHLEN];
	char *last_slash;
	struct stat st;
	long long toolchains_dir_mtime;
	long long toolchain_mtime;

	toolchain = strstr(resolved_path, ".xctoolchain/");
	if (!toolchain) {
		return false;
	}
	end = strchr(toolchain, '/');
	assert(end != NULL);
	strlcpy(toolchain_path, resolved_path, sizeof(toolchain_path));
	toolchain_path[end - resolved_path] = '\0';
	strlcpy(toolchains_dir, toolchain_path, sizeof(toolchains_dir));
	last_slash = strrchr(toolchains_dir, '/');
	if (last_slash) {
		*last_slash = '\0';
	}
	if (stat(toolchains_dir, &st) < 0) {
		syserror("couldn't stat toolchains directory: '%s'", toolchains_dir);
		toolchains_dir_mtime = -1;
	} else {
		toolchains_dir_mtime = st.st_mtimespec.tv_sec;
	}
	if (stat(toolchain_path, &st) < 0) {
		syserror("couldn't stat toolchain: '%s'", toolchain_path);
		toolchain_mtime = -1;
	} else {
		toolchain_mtime = st.st_mtimespec.tv_sec;
	}
	snprintf(signature_out, 0x400uLL, "%lld|%lld", toolchains_dir_mtime, toolchain_mtime);
	snprintf(cache_key_out, 0x400uLL, "%s|<toolchain-signature>", resolved_path);
	return true;
}

struct xcinfocache *
xcinfocache_create(const char *developer_dir)
{
	char temp_dir[MAXPATHLEN + 4];
	char *cache_path;
	char *value;
	char *developer_dir_buf;
	char *developer_dir_copy;
	struct xcinfocache *cache;

	value = getenv("xcrun_db");
	if (value) {
		cache_path = path_clean_copy(value);
		if (cache_path && *cache_path == '/') {
			goto cache_ready;
		}
		warning("environment variable 'xcrun_db' is not absolute, ignoring");
		free(cache_path);
	}
	if (!confstr(_CS_DARWIN_USER_TEMP_DIR, temp_dir, sizeof(temp_dir))) {
		warning("confstr() failed with code %i: couldn't get path of DARWIN_USER_TEMP_DIR; using /tmp instead", *__error());
		strcpy(temp_dir, "/tmp");
	}
	value = path_clean_copy(temp_dir);
	cache_path = msprintf("%s/%s", value, "xcrun_db");
	free(value);

cache_ready:
	developer_dir_buf = path_clean_copy((char *)developer_dir);
	developer_dir = developer_dir_buf;
	for (value = developer_dir_buf + strlen(developer_dir_buf) - 1;
	     value > developer_dir_buf && *value == '/';
	     --value) {
		*value = '\0';
	}
	assert(developer_dir && developer_dir[0] == '/');
	if (access(developer_dir, R_OK)) {
		syserror("developer directory '%s' isn't accessible", developer_dir);
		free(cache_path);
		free(developer_dir_buf);
		return NULL;
	}
	developer_dir_copy = developer_dir_buf;

	cache = calloc(1, sizeof(*cache));
	cache->cache_path = cache_path;
	cache->developer_dir = developer_dir_copy;
	cache->was_cltools = strendswith(developer_dir_copy, "CommandLineTools");
	cache->sdkroot = getenv("SDKROOT");
	cache->toolchains = getenv("TOOLCHAINS");
	cache->requested_toolchains = xcinfocache_dup_or_empty(cache->toolchains);
	cache->toolchains = NULL;
	value = getenv("XCODE_DEVELOPER_USR_PATH");
	cache->developer_usr_path = value ? path_clean_copy(value) : strdup("");
	value = getenv("EXTERNAL_TOOLCHAINS_DIR");
	cache->external_toolchains_dir = value ? path_clean_copy(value) : strdup("");
	value = getenv("XCODE_OVERRIDING_SDKS_DIRECTORY");
	cache->xcode_overriding_sdks_dir = value ? path_clean_copy(value) : strdup("");
	value = getenv("__XCODE_BUILT_PRODUCTS_DIR_PATHS");
	cache->built_products_dir_paths = value ? path_clean_copy(value) : strdup("");
	cache->skip_cache = util_get_bool_from_environment("xcrun_nocache");
	cache->verbose = util_get_bool_from_environment("xcrun_verbose");

#if !TARGET_OS_OSX
	if (!*cache->developer_usr_path) {
		free(cache->developer_usr_path);
		cache->developer_usr_path = strcmp(developer_dir_copy, "/") == 0
		    ? strdup("/usr")
		    : msprintf("%s/usr", developer_dir_copy);
	}
	cache->profile = strdup("");
	cache->toolchain_search_paths = strdup("");
	cache->sdk_search_paths = strdup("");
	cache->makefiles_path = strdup("");
	if (!cache->profile || !cache->toolchain_search_paths || !cache->sdk_search_paths || !cache->makefiles_path
	    || !xcinfocache_non_osx_refresh_config_state(cache)) {
		xcinfocache_free(cache);
		return NULL;
	}
	cache->path_of_xcodebuild = NULL;
	return cache;
#else
	cache->profile = NULL;
	if (!*cache->external_toolchains_dir && !*cache->xcode_overriding_sdks_dir && !*cache->built_products_dir_paths) {
		cache->toolchain_search_paths = cache->developer_usr_path;
		cache->sdk_search_paths = "";
		cache->path_of_xcodebuild = msprintf("%s/usr/bin/xcodebuild", developer_dir_copy);
		return cache;
	}

	cache->toolchain_search_paths = msprintf("%s|%s|%s|%s",
	    cache->developer_usr_path,
	    cache->external_toolchains_dir,
	    cache->xcode_overriding_sdks_dir,
	    cache->built_products_dir_paths);
	cache->sdk_search_paths = msprintf("%s|%s",
	    cache->xcode_overriding_sdks_dir,
	    cache->built_products_dir_paths);
	cache->path_of_xcodebuild = *cache->built_products_dir_paths
	    ? util_find_executable_in_paths_string("xcodebuild", cache->built_products_dir_paths)
	    : NULL;
	if (!cache->path_of_xcodebuild) {
		cache->path_of_xcodebuild = msprintf("%s/usr/bin/xcodebuild", developer_dir_copy);
	}
	return cache;
#endif
}

void
xcinfocache_note_variables(struct xcinfocache *cache)
{
	note("PATH = '%s'", getenv("PATH"));
	note("SDKROOT = '%s'", cache->sdkroot);
	note("TOOLCHAINS = '%s'", cache->toolchains);
	note("DEVELOPER_DIR = '%s'", cache->developer_dir);
	note("XCODE_DEVELOPER_USR_PATH = '%s'", cache->developer_usr_path);
	if (*cache->external_toolchains_dir) {
		note("EXTERNAL_TOOLCHAINS_DIR = '%s'", cache->external_toolchains_dir);
	}
	if (*cache->xcode_overriding_sdks_dir) {
		note("XCODE_OVERRIDING_SDKS_DIRECTORY = '%s'", cache->xcode_overriding_sdks_dir);
	}
	if (*cache->built_products_dir_paths) {
		note("__XCODE_BUILT_PRODUCTS_DIR_PATHS = '%s'", cache->built_products_dir_paths);
	}
	note("xcrun_db = '%s'", cache->cache_path);
}

int
xcinfocache_open_cache(struct xcinfocache *cache, bool debug_log, bool was_xcode_utility, bool check_license)
{
#if !TARGET_OS_OSX
	struct stat st;
	char *timestamp;
	char *timestamp_key;
	struct diskstrmap *db;
	char *cached_timestamp;
	char *config_signature;
#if ENABLE_PLATFORM_EXTENSIONS
	char *toolshim_signature;
#endif

	(void)check_license;
	cache->db = diskstrmap_open(cache->cache_path, cache->reset_cache, debug_log);
	if (was_xcode_utility || cache->was_cltools) {
		return 0;
	}

	if (stat(cache->developer_dir, &st) < 0) {
		syserror("couldn't stat developer root '%s'", cache->developer_dir);
		timestamp = "";
	} else {
		timestamp = msprintf("%lld", st.st_mtimespec.tv_sec);
	}
#if ENABLE_CONFIG
	config_signature = xcselect_get_config_signature();
	if (!config_signature) {
		config_signature = strdup("");
	}
#else
	config_signature = strdup("");
#endif
#if ENABLE_PLATFORM_EXTENSIONS
	toolshim_signature = toolshim_get_signature();
	if (!toolshim_signature) {
		toolshim_signature = strdup("");
	}
	timestamp = msprintf("%s|%s|%s",
	    timestamp,
	    config_signature ? config_signature : "",
	    toolshim_signature ? toolshim_signature : "");
	free(toolshim_signature);
#else
	timestamp = msprintf("%s|%s", timestamp, config_signature ? config_signature : "");
#endif
	free(config_signature);
	timestamp_key = msprintf("%s|%s|%s|<timestamp>", cache->developer_dir, cache->profile ? cache->profile : "", cache->toolchains ? cache->toolchains : "");
	db = cache->db;
	if (db && !cache->skip_cache) {
		cached_timestamp = diskstrmap_lookup(db, timestamp_key);
		if (cached_timestamp && !strcmp(cached_timestamp, timestamp)) {
			return 0;
		}
		if (cached_timestamp) {
			cache->db = diskstrmap_open(cache->cache_path, true, debug_log);
		}
	}
	if (cache->db) {
		diskstrmap_insert(cache->db, timestamp_key, timestamp);
	}
	return 0;
#else
	char *developer_dir;
	char *app_dir;
	char *developer_dir_realpath;
	char *xcode_info_plist;
	struct stat st;
	const char *timestamp;
	char home_toolchains_dir[MAXPATHLEN];
	char *home;
	char *timestamp_key;
	struct diskstrmap *db;
	char *cached_timestamp;
	const char *home_for_key;
	char *argv[4];
	pid_t pid;
	int status;
	char *escaped_path;

	cache->db = diskstrmap_open(cache->cache_path, cache->reset_cache, debug_log);
	if (was_xcode_utility || cache->was_cltools) {
		return 0;
	}

	developer_dir = cache->developer_dir;
	app_dir = strstr(developer_dir, ".app/");
	if ((!app_dir
	        && ((developer_dir_realpath = realpath(developer_dir, NULL)) == NULL
	            || ((developer_dir = developer_dir_realpath), (app_dir = strstr(developer_dir_realpath, ".app/")) == NULL)))
	    || ((xcode_info_plist = msprintf("%s/Contents/Info.plist",
	             path_clean_copy(strndup(developer_dir, app_dir - developer_dir + 5)))) == NULL)) {
		error(
		    "unable to find Xcode installation from active developer path \"%s\", use xcode-select to change",
		    cache->developer_dir);
		return 1;
	}
	if (stat(xcode_info_plist, &st) < 0) {
		syserror("couldn't stat Xcode's Info.plist", xcode_info_plist);
		timestamp = "";
	} else {
		timestamp = msprintf("%lld", st.st_mtimespec.tv_sec);
	}
	if (!stat("/Library/Developer/Toolchains", &st)) {
		timestamp = msprintf("%s|%lld", timestamp, st.st_mtimespec.tv_sec);
	}
	home = getenv("HOME");
	if (home) {
		strlcpy(home_toolchains_dir, home, sizeof(home_toolchains_dir));
		path_append(home_toolchains_dir, "Library/Developer/Toolchains");
		if (!stat(home_toolchains_dir, &st)) {
			timestamp = msprintf("%s|%lld", timestamp, st.st_mtimespec.tv_sec);
		}
	}
	if (*cache->external_toolchains_dir && !stat(cache->external_toolchains_dir, &st)) {
		timestamp = msprintf("%s|%lld", timestamp, st.st_mtimespec.tv_sec);
	}
	if (!timestamp) {
		return 1;
	}

	home = getenv("HOME");
	home_for_key = home ? home : "<missing>";
	timestamp_key = msprintf("%s|%s|%s|<timestamp>", cache->developer_dir, home_for_key, cache->external_toolchains_dir);
	db = cache->db;
	if (db && !cache->skip_cache) {
		cached_timestamp = diskstrmap_lookup(db, timestamp_key);
		if (cached_timestamp) {
			if (!strcmp(cached_timestamp, timestamp)) {
				return 0;
			}
			if (cache->verbose) {
				note("reinitializing cache (Xcode signature changed)", cache->developer_dir, home_for_key, cache->external_toolchains_dir);
			}
			cache->db = diskstrmap_open(cache->cache_path, true, debug_log);
		}
	}

	argv[0] = cache->path_of_xcodebuild;
	argv[1] = "-license";
	argv[2] = check_license ? "check" : "status";
	argv[3] = NULL;
	while (posix_spawn(&pid, cache->path_of_xcodebuild, NULL, NULL, argv, environ)) {
		if (*__error() != EINTR) {
			escaped_path = path_escape_shell_copy(cache->path_of_xcodebuild);
			syserror("couldn't spawn '%s'", escaped_path);
			error("unable to locate xcodebuild, please make sure the path to the Xcode folder is set correctly!", cache->developer_dir);
			error("You can set the path to the Xcode folder using /usr/bin/xcode-select -switch");
			return 71;
		}
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (*__error() != EINTR) {
			syserror("couldn't waitpid on pid %i", pid);
			error("unable to locate xcodebuild, please make sure the path to the Xcode folder is set correctly!", cache->developer_dir);
			error("You can set the path to the Xcode folder using /usr/bin/xcode-select -switch");
			return 71;
		}
	}
	if ((status & 0x7F) != 0) {
		error("unable to locate xcodebuild, please make sure the path to the Xcode folder is set correctly!", cache->developer_dir);
		error("You can set the path to the Xcode folder using /usr/bin/xcode-select -switch");
		return 71;
	}
	if (!WEXITSTATUS(status)) {
		db = cache->db;
		if (db) {
			diskstrmap_insert(db, timestamp_key, timestamp);
			return 0;
		}
	}
	return WEXITSTATUS(status);
#endif
}

void
xcinfocache_free(struct xcinfocache *cache)
{
	if (cache->db) {
		if (cache->db->contents) {
			munmap(cache->db->contents,
			    cache->db->contents->header.strtab_size +
			    16LL * cache->db->contents->header.entry_count + 16);
		}
		if (cache->db->log_file) {
			fclose(cache->db->log_file);
		}
		free(cache->db->log_path);
		free(cache->db->path);
		free(cache->db);
	}
	free(cache->cache_path);
	free(cache->developer_dir);
	free(cache->path_of_xcodebuild);
	free(cache->makefiles_path);
	free(cache->profile);
	free(cache->requested_sdkroot);
	free(cache->requested_toolchains);
#if !TARGET_OS_OSX
	free(cache->toolchains);
	free(cache->toolchain_search_paths);
	free(cache->sdk_search_paths);
#endif
	free(cache);
}

bool
xcinfocache_get_reset_cache(struct xcinfocache *cache)
{
	return cache->reset_cache;
}

bool
xcinfocache_is_xcode_utility(const char *tool_name)
{
	return tool_name && (!strcmp(tool_name, "xcodebuild") || !strcmp(tool_name, "xed"));
}

void
xcinfocache_set_reset_cache(struct xcinfocache *cache, bool reset_cache)
{
	assert(!cache->db && "cannot set reset cache value after open!");
	cache->reset_cache = reset_cache;
}

void
xcinfocache_set_skip_cache(struct xcinfocache *cache, bool skip_cache)
{
	assert(!cache->db && "cannot set skip cache value after open!");
	cache->skip_cache = skip_cache;
}

void
xcinfocache_set_profile(struct xcinfocache *cache, const char *profile)
{
	assert(!cache->db && "cannot set profile value after open!");
#if !TARGET_OS_OSX
	free(cache->profile);
	cache->profile = xcinfocache_dup_or_empty(profile);
	xcinfocache_non_osx_refresh_config_state(cache);
#else
	free(cache->profile);
	cache->profile = strdup(profile);
#endif
}

void
xcinfocache_set_sdkroot(struct xcinfocache *cache, const char *sdkroot)
{
	assert(!cache->db && "cannot set reset cache value after open!");
	free(cache->requested_sdkroot);
	cache->requested_sdkroot = strdup(sdkroot);
	cache->sdkroot = strdup(sdkroot);
	cache->sdkroot_set = true;
}

void
xcinfocache_set_toolchains(struct xcinfocache *cache, const char *toolchains)
{
	assert(!cache->db && "cannot set toolchains value after open!");
#if !TARGET_OS_OSX
	free(cache->requested_toolchains);
	cache->requested_toolchains = xcinfocache_dup_or_empty(toolchains);
	xcinfocache_non_osx_refresh_config_state(cache);
#else
	cache->toolchains = (char *)toolchains;
#endif
	setenv("TOOLCHAINS", toolchains, 1);
}

void
xcinfocache_set_verbose(struct xcinfocache *cache, bool verbose)
{
	assert(!cache->db && "cannot set verbose value after open!");
	cache->verbose = verbose;
}

char *
xcinfocache_lookup_sdk_property(struct xcinfocache *cache, const char *property_name)
{
	char *sdkroot;
	int sdkroot_first_char;
	char *resolved_sdkroot;
	char *cache_key;
	struct diskstrmap *db;
	char *cached_value;
	const char *command;
	FILE *pipe;
	FILE *pipe_file;
	char *value;
	struct stat st;
	const char *lookup_key;

	sdkroot = cache->sdkroot;
	if (!strcmp(sdkroot, "/") || ((sdkroot_first_char = (unsigned char)*sdkroot), !*sdkroot)) {
		resolved_sdkroot = cltools_lookup_boot_system_sdk(cache->developer_dir);
		if (resolved_sdkroot) {
			sdkroot = resolved_sdkroot;
		} else {
			sdkroot = "macosx";
		}
		sdkroot_first_char = (unsigned char)*sdkroot;
	}
	if (sdkroot_first_char == '/') {
		if (!strcmp(property_name, "Path")) {
			return sdkroot;
		}
		if (cache->was_cltools) {
			resolved_sdkroot = sdkroot;
			goto lookup_cltools_property;
		}
	} else if (cache->was_cltools) {
		resolved_sdkroot = cltools_lookup_sdk_by_key(cache->developer_dir, sdkroot);
		if (!resolved_sdkroot) {
			error("SDK \"%s\" cannot be located", sdkroot);
			return NULL;
		}
lookup_cltools_property:
		if (!strcmp(property_name, "Path")) {
			return resolved_sdkroot;
		}
		if (!strcmp(property_name, "SDKVersion")) {
			lookup_key = "ProductVersion";
		} else {
			if (strcmp(property_name, "ProductBuildVersion")) {
				error("unable to lookup item '%s' from command line tools installation", property_name);
				return NULL;
			}
			lookup_key = "ProductBuildVersion";
		}
		return (char *)_cltools_lookup_property_in_path(
		    resolved_sdkroot,
		    "System/Library/CoreServices/SystemVersion.plist",
		    lookup_key,
		    NULL);
	}

	cache_key = msprintf("%s|%s|%s|%s<sdklookup>|%s",
	    cache->developer_dir,
	    cache->profile ? cache->profile : "",
	    cache->toolchains ? cache->toolchains : "",
	    sdkroot,
	    property_name);
	db = cache->db;
	if (!db
	    || cache->skip_cache
	    || ((cached_value = diskstrmap_lookup(db, cache_key)) == NULL)
	    || ((!strcmp(property_name, "Path")) && stat(cached_value, &st))) {
		path_escape_shell_copy(cache->path_of_xcodebuild);
		path_escape_shell_copy(sdkroot);
		path_escape_shell_copy((char *)property_name);
		command = msprintf("%s -sdk %s -version %s", cache->path_of_xcodebuild, sdkroot, property_name);
		if (cache->verbose) {
			note("looking up SDK with '%s'", command);
			xcinfocache_note_variables(cache);
		}
		pipe = popen(command, "r");
		if (!pipe) {
			return NULL;
		}
		pipe_file = pipe;
		value = fparseln(pipe, NULL, NULL, NULL, 0);
		sdkroot = NULL;
		if (!pclose(pipe_file)) {
			if (value) {
				sdkroot = value;
			} else {
				sdkroot = "";
			}
			db = cache->db;
			if (db) {
				diskstrmap_insert(db, cache_key, sdkroot);
			}
			if (cache->verbose) {
				note("lookup resolved to: '%s'", sdkroot);
			}
		}
		return sdkroot;
	}
	return strdup(cached_value);
}

char *
xcinfocache_resolve_sdkroot(struct xcinfocache *cache, const char *tool_name, bool is_override_stub)
{
#if !TARGET_OS_OSX
	char *sdkroot;
	char *resolved_sdkroot;
	char *value;
	char sdk_key[1024];
	struct stat st;

	(void)tool_name;
	(void)is_override_stub;
	sdkroot = cache->sdkroot;
	if (!sdkroot || !*sdkroot) {
#if ENABLE_CONFIG
		{
			char profile_key[1024];
			const char *profile_name;

			profile_name = (cache->profile && *cache->profile) ? cache->profile : "default";
			snprintf(profile_key, sizeof(profile_key), "profile:%s:sdk", profile_name);
			value = xcselect_get_config_string(profile_key);
		}
		if ((!value || !*value)) {
			value = xcselect_get_config_string("global:default_sdk");
		}
		if ((!value || !*value)) {
			value = xcselect_get_config_string("ios:sdkroot");
		}
		if ((!value || !*value)) {
			value = xcselect_get_config_string("ios.sdkroot");
		}
		if (value && *value) {
			sdkroot = value;
		} else {
			sdkroot = "/";
		}
#else
		sdkroot = "/";
#endif
	}
	if (!cache->requested_sdkroot && sdkroot) {
		cache->requested_sdkroot = strdup(sdkroot);
	}

#if ENABLE_CONFIG
	if (sdkroot && *sdkroot) {
		char *canonical_sdk_key;

		resolved_sdkroot = xcinfocache_non_osx_lookup_configured_sdk_path(sdkroot);
		if (resolved_sdkroot) {
			goto validate_resolved_sdkroot;
		}
		canonical_sdk_key = xcinfocache_non_osx_lookup_canonical_sdk_key(sdkroot);
		if (canonical_sdk_key) {
			resolved_sdkroot = xcinfocache_non_osx_lookup_sdk_in_paths(cache->sdk_search_paths, canonical_sdk_key);
			if (!resolved_sdkroot) {
				sdkroot = canonical_sdk_key;
			} else {
				free(canonical_sdk_key);
			}
		} else {
			resolved_sdkroot = xcinfocache_non_osx_lookup_sdk_in_paths(cache->sdk_search_paths, sdkroot);
		}
		if (resolved_sdkroot) {
			goto validate_resolved_sdkroot;
		}
	}
#endif

	if (*sdkroot == '/') {
		resolved_sdkroot = strdup(sdkroot);
	} else if (!strcmp(sdkroot, "host") || !strcmp(sdkroot, "rootfs")) {
		resolved_sdkroot = strdup(cache->developer_dir);
	} else if (!strcmp(sdkroot, "iphoneos")) {
		if (strcmp(cache->developer_dir, "/") == 0) {
			resolved_sdkroot = strdup("/");
		} else {
			resolved_sdkroot = strdup(cache->developer_dir);
		}
	} else {
		if (strcmp(cache->developer_dir, "/") == 0) {
			resolved_sdkroot = msprintf("/%s", sdkroot);
		} else {
			resolved_sdkroot = msprintf("%s/%s", cache->developer_dir, sdkroot);
		}
	}
validate_resolved_sdkroot:
	if (stat(resolved_sdkroot, &st) || !S_ISDIR(st.st_mode)) {
		free(resolved_sdkroot);
		if (strcmp(cache->developer_dir, "/") == 0) {
			resolved_sdkroot = strdup("/");
		} else {
			resolved_sdkroot = strdup(cache->developer_dir);
		}
	}
	cache->sdkroot = resolved_sdkroot;
	cache->sdkroot_set = true;
	cache->sdkroot_resolved = true;
	if (!cache->platform_path) {
		cache->platform_path = strdup(cache->developer_dir);
	}
	return cache->sdkroot;
#else
	char *result;
	char *sdkroot;
	char *lookup_path;
	char *resolved_sdkroot;

	result = (char *)xcinfocache_is_xcode_utility(tool_name);
	if ((bool)result
	    || (tool_name
	        && is_override_stub
	        && ((!strcmp(tool_name, "gnumake")) || (!strcmp(tool_name, "make"))))) {
		if (!cache->sdkroot) {
			cache->sdkroot = "";
		}
		return result;
	}

	sdkroot = cache->sdkroot;
	if (!sdkroot || !*sdkroot) {
		if (tool_name
		    && (strstartswith(tool_name, "swift")
		        || strstartswith(tool_name, "sourcekit")
		        || !strcmp(tool_name, "lldb")
		        || xcinfocache_is_xcode_utility(tool_name)
		        || !strcmp(tool_name, "xctest"))) {
			sdkroot = "macosx";
		} else {
			resolved_sdkroot = cltools_lookup_boot_system_sdk(cache->developer_dir);
			if (resolved_sdkroot) {
				sdkroot = resolved_sdkroot;
			} else {
				sdkroot = "macosx";
			}
		}
		cache->sdkroot = sdkroot;
		cache->sdkroot_set = true;
		cache->sdkroot_resolved = true;
	}

	lookup_path = xcinfocache_lookup_sdk_property(cache, "Path");
	if (!lookup_path || !*lookup_path) {
		lookup_path = cache->sdkroot;
	}
	cache->sdkroot = lookup_path;
	if (strcmp(lookup_path, sdkroot)) {
		cache->sdkroot_set = true;
	}
	if (!cache->was_cltools) {
		if (strstartswith(lookup_path, cache->developer_dir)) {
			result = xcinfocache_lookup_sdk_property(cache, "PlatformPath");
		} else {
			result = msprintf("%s/Platforms/MacOSX.platform", cache->developer_dir);
		}
		cache->platform_path = result;
	}
	return result;
#endif
}

#if ENABLE_PLATFORM_EXTENSIONS
char *
xcrun_resolve_host_sdk_path(char *developer_dir, const char *sdk_name)
{
	struct xcinfocache *cache;
	char *result;

	cache = xcinfocache_create(developer_dir);
	if (!cache) {
		return NULL;
	}
	if (sdk_name && *sdk_name) {
		xcinfocache_set_sdkroot(cache, sdk_name);
	}
	if (xcinfocache_open_cache(cache, false, false, false)) {
		xcinfocache_free(cache);
		return NULL;
	}
	xcinfocache_resolve_sdkroot(cache, NULL, false);
	result = cache->sdkroot ? strdup(cache->sdkroot) : NULL;
	xcinfocache_free(cache);
	return result;
}
#endif
