#include <sys/stat.h>

#include "internal.h"

const char *
_cltools_lookup_property_in_path(const char *sdk_path, const char *plist_name, const char *key, const char *subkey)
{
	CFURLRef url;
	CFPropertyListRef plist;
	CFDictionaryRef dict;
	CFDictionaryRef subdict;
	CFTypeRef value;
	CFStringRef key_ref;
	CFStringRef subkey_ref;
	char buffer[PATH_MAX];

	url = create_url_with_path_relative_to_base(CFStringCreateWithCString(NULL, plist_name, kCFStringEncodingUTF8), false, (char *)sdk_path);
	if (!url) {
		return NULL;
	}
	plist = read_property_list(url);
	CFRelease(url);
	if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
		if (plist) {
			CFRelease(plist);
		}
		return NULL;
	}
	dict = (CFDictionaryRef)plist;
	if (subkey) {
		subkey_ref = CFStringCreateWithCString(NULL, subkey, kCFStringEncodingUTF8);
		value = (CFTypeRef)CFDictionaryGetValue(dict, subkey_ref);
		CFRelease(subkey_ref);
		if (!value || CFGetTypeID(value) != CFDictionaryGetTypeID()) {
			CFRelease(plist);
			return NULL;
		}
		subdict = (CFDictionaryRef)value;
	} else {
		subdict = dict;
	}
	key_ref = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	value = (CFTypeRef)CFDictionaryGetValue(subdict, key_ref);
	CFRelease(key_ref);
	if (!value || CFGetTypeID(value) != CFStringGetTypeID()) {
		CFRelease(plist);
		return NULL;
	}
	if (!CFStringGetCString((CFStringRef)value, buffer, sizeof(buffer), kCFStringEncodingUTF8)) {
		CFRelease(plist);
		return NULL;
	}
	CFRelease(plist);
	return strdup(buffer);
}

char *
cltools_search_for_utility(const char *developer_dir, const char *tool_name)
{
	char *candidate;
	char *path_env;

#if !TARGET_OS_OSX
	if (strcmp(developer_dir, "/") == 0) {
		candidate = msprintf("/usr/bin/%s", tool_name);
	} else {
		candidate = msprintf("%s/usr/bin/%s", developer_dir, tool_name);
	}
#else
	candidate = msprintf("%s/usr/bin/%s", developer_dir, tool_name);
#endif
	if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
		return candidate;
	}
	free(candidate);
	path_env = getenv("PATH");
	if (!path_env) {
		path_env = "/usr/bin:/bin";
	}
	return util_find_executable_in_paths_string(tool_name, path_env);
}

char *
platform_extension_search_for_utility(struct xcinfocache *cache, const char *tool_name)
{
#if !TARGET_OS_OSX
	char *candidate;
	char *path_env;
	char *configured_tool;
	char key[1024];
	const char *sdk_selector;

	sdk_selector = (cache->requested_sdkroot && *cache->requested_sdkroot)
	    ? cache->requested_sdkroot
	    : cache->sdkroot;

#if ENABLE_CONFIG
	configured_tool = platform_extension_rule_exec_for_utility(cache, tool_name);
	if (configured_tool && *configured_tool) {
		candidate = strdup(configured_tool);
		if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
			return candidate;
		}
		free(candidate);
	}

	if (cache->toolchains && *cache->toolchains) {
		if (sdk_selector && *sdk_selector) {
			snprintf(key, sizeof(key), "toolchain:%s:tool.%s[%s]", cache->toolchains, tool_name, sdk_selector);
			configured_tool = xcselect_get_config_string(key);
			if (configured_tool && *configured_tool) {
				candidate = strdup(configured_tool);
				if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
					return candidate;
				}
				free(candidate);
			}
		}

		snprintf(key, sizeof(key), "toolchain:%s:tool.%s", cache->toolchains, tool_name);
		configured_tool = xcselect_get_config_string(key);
		if (configured_tool && *configured_tool) {
			candidate = strdup(configured_tool);
			if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
				return candidate;
			}
			free(candidate);
		}
	}
#endif

	if (cache->toolchain_search_paths && *cache->toolchain_search_paths) {
		candidate = util_find_executable_in_paths_string(tool_name, cache->toolchain_search_paths);
		if (candidate && !is_path_xcrun_shim(candidate)) {
			return candidate;
		}
		free(candidate);
	}

	if (cache->sdkroot && *cache->sdkroot == '/') {
		if (strcmp(cache->sdkroot, "/") == 0) {
			candidate = msprintf("/usr/bin/%s", tool_name);
		} else {
			candidate = msprintf("%s/usr/bin/%s", cache->sdkroot, tool_name);
		}
		if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
			return candidate;
		}
		free(candidate);
	}

	candidate = cltools_search_for_utility(cache->developer_dir, tool_name);
	if (candidate) {
		return candidate;
	}

	path_env = getenv("PATH");
	if (!path_env) {
		path_env = "/usr/bin:/bin";
	}
	return util_find_executable_in_paths_string(tool_name, path_env);
#else
	(void)cache;
	return cltools_search_for_utility(cache->developer_dir, tool_name);
#endif
}

#if !TARGET_OS_OSX && ENABLE_CONFIG
static bool
platform_extension_rule_match_value(const char *pattern, const char *value)
{
	const char *wildcard;

	if (!pattern || !*pattern) {
		return true;
	}
	if (!value) {
		value = "";
	}
	if (!strcmp(pattern, value)) {
		return true;
	}
	wildcard = strchr(pattern, '*');
	if (!wildcard) {
		return false;
	}
	if (wildcard == pattern) {
		size_t suffix_length = strlen(wildcard + 1);
		size_t value_length = strlen(value);
		if (!suffix_length) {
			return true;
		}
		return value_length >= suffix_length && !strcmp(value + value_length - suffix_length, wildcard + 1);
	}
	if (!wildcard[1]) {
		return !strncmp(pattern, value, (size_t)(wildcard - pattern));
	}
	return false;
}

static bool
platform_extension_rule_matches(struct xcinfocache *cache, const char *rule_name, const char *tool_name)
{
	char key[1024];
	char *value;

	snprintf(key, sizeof(key), "rule:%s:match.toolchain", rule_name);
	value = xcselect_get_config_string(key);
	if (value && !platform_extension_rule_match_value(value, cache->toolchains ? cache->toolchains : "")) {
		return false;
	}

	snprintf(key, sizeof(key), "rule:%s:match.profile", rule_name);
	value = xcselect_get_config_string(key);
	if (value && !platform_extension_rule_match_value(value, cache->profile ? cache->profile : "")) {
		return false;
	}

	snprintf(key, sizeof(key), "rule:%s:match.sdk", rule_name);
	value = xcselect_get_config_string(key);
	if (value && !platform_extension_rule_match_value(value,
	        (cache->requested_sdkroot && *cache->requested_sdkroot) ? cache->requested_sdkroot : (cache->sdkroot ? cache->sdkroot : ""))) {
		return false;
	}

	snprintf(key, sizeof(key), "rule:%s:match.tool", rule_name);
	value = xcselect_get_config_string(key);
	if (value && !platform_extension_rule_match_value(value, tool_name ? tool_name : "")) {
		return false;
	}

	return true;
}

static int
platform_extension_rule_specificity(struct xcinfocache *cache, const char *rule_name, const char *tool_name)
{
	static const char *const fields[] = {
		"match.profile",
		"match.toolchain",
		"match.sdk",
		"match.tool",
	};
	char key[1024];
	int score;
	size_t i;

	(void)cache;
	(void)tool_name;
	score = 0;
	for (i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
		char *value;

		snprintf(key, sizeof(key), "rule:%s:%s", rule_name, fields[i]);
		value = xcselect_get_config_string(key);
		if (value && *value) {
			score += strchr(value, '*') ? 1 : 2;
		}
	}
	return score;
}

static bool
platform_extension_rule_name_from_key(const char *key, char *rule_name, size_t rule_name_size)
{
	char *field;

	field = strstr(key, ":match.");
	if (!field) {
		field = strstr(key, ":apply.");
	}
	if (!field) {
		return false;
	}
	snprintf(rule_name, rule_name_size, "%.*s", (int)(field - key - 5), key + 5);
	return true;
}

static char *
platform_extension_find_best_rule(struct xcinfocache *cache, const char *tool_name, const char *apply_field)
{
	char **keys;
	size_t key_count;
	size_t i;
	char *best_rule;
	int best_score;
	char apply_suffix[256];

	keys = xcselect_get_config_keys_with_prefix("rule:", &key_count);
	if (!keys) {
		return NULL;
	}

	snprintf(apply_suffix, sizeof(apply_suffix), ":%s", apply_field);
	best_rule = NULL;
	best_score = -1;
	for (i = 0; i < key_count; i++) {
		char rule_name[512];
		int score;

		if (!strstr(keys[i], apply_suffix)) {
			free(keys[i]);
			continue;
		}
		if (!platform_extension_rule_name_from_key(keys[i], rule_name, sizeof(rule_name))) {
			free(keys[i]);
			continue;
		}
		if (!platform_extension_rule_matches(cache, rule_name, tool_name)) {
			free(keys[i]);
			continue;
		}
		score = platform_extension_rule_specificity(cache, rule_name, tool_name);
		if (!best_rule || score > best_score) {
			free(best_rule);
			best_rule = strdup(rule_name);
			best_score = score;
		}
		free(keys[i]);
	}
	free(keys);
	return best_rule;
}

char *
platform_extension_rule_exec_for_utility(struct xcinfocache *cache, const char *tool_name)
{
	char *best_rule;
	char lookup_key[1024];
	char *value;

	best_rule = platform_extension_find_best_rule(cache, tool_name, "apply.exec");
	if (!best_rule) {
		return NULL;
	}
	snprintf(lookup_key, sizeof(lookup_key), "rule:%s:apply.exec", best_rule);
	value = xcselect_get_config_string(lookup_key);
	free(best_rule);
	return value;
}

size_t
platform_extension_rule_append_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	char *best_rule;
	char lookup_key[1024];
	size_t count;
	char **values;

	if (args_out) {
		*args_out = NULL;
	}
	best_rule = platform_extension_find_best_rule(cache, tool_name, "apply.append_arg");
	if (!best_rule) {
		return 0;
	}
	snprintf(lookup_key, sizeof(lookup_key), "rule:%s:apply.append_arg", best_rule);
	count = xcselect_get_config_strings(lookup_key, &values);
	free(best_rule);
	if (args_out) {
		*args_out = values;
	} else {
		free(values);
	}
	return count;
}

size_t
platform_extension_rule_remove_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	char *best_rule;
	char lookup_key[1024];
	size_t count;
	char **values;

	if (args_out) {
		*args_out = NULL;
	}
	best_rule = platform_extension_find_best_rule(cache, tool_name, "apply.remove_arg");
	if (!best_rule) {
		return 0;
	}
	snprintf(lookup_key, sizeof(lookup_key), "rule:%s:apply.remove_arg", best_rule);
	count = xcselect_get_config_strings(lookup_key, &values);
	free(best_rule);
	if (args_out) {
		*args_out = values;
	} else {
		free(values);
	}
	return count;
}

size_t
platform_extension_rule_prepend_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	char *best_rule;
	char lookup_key[1024];
	size_t count;
	char **values;

	if (args_out) {
		*args_out = NULL;
	}
	best_rule = platform_extension_find_best_rule(cache, tool_name, "apply.prepend_arg");
	if (!best_rule) {
		return 0;
	}
	snprintf(lookup_key, sizeof(lookup_key), "rule:%s:apply.prepend_arg", best_rule);
	count = xcselect_get_config_strings(lookup_key, &values);
	free(best_rule);
	if (args_out) {
		*args_out = values;
	} else {
		free(values);
	}
	return count;
}

size_t
platform_extension_rule_env_for_utility(struct xcinfocache *cache, const char *tool_name, char ***entries_out)
{
	char **entries;
	size_t count;
	char *best_rule;
	char lookup_prefix[1024];
	char **keys;
	size_t key_count;
	size_t i;

	if (entries_out) {
		*entries_out = NULL;
	}
	best_rule = platform_extension_find_best_rule(cache, tool_name, "apply.env");
	if (!best_rule) {
		return 0;
	}
	snprintf(lookup_prefix, sizeof(lookup_prefix), "rule:%s:apply.env.", best_rule);
	keys = xcselect_get_config_keys_with_prefix(lookup_prefix, &key_count);
	free(best_rule);
	if (!keys) {
		return 0;
	}
	entries = NULL;
	count = 0;
	for (i = 0; i < key_count; i++) {
		char **new_entries;
		new_entries = realloc(entries, (count + 1) * sizeof(char *));
		if (!new_entries) {
			for (size_t j = 0; j < count; j++) {
				free(entries[j]);
			}
			free(entries);
			for (; i < key_count; i++) {
				free(keys[i]);
			}
			free(keys);
			return 0;
		}
		entries = new_entries;
		entries[count++] = strdup(keys[i]);
		free(keys[i]);
	}
	free(keys);
	if (entries_out) {
		*entries_out = entries;
	} else {
		for (i = 0; i < count; i++) {
			free(entries[i]);
		}
		free(entries);
	}
	return count;
}
#else
char *
platform_extension_rule_exec_for_utility(struct xcinfocache *cache, const char *tool_name)
{
	(void)cache;
	(void)tool_name;
	return NULL;
}

size_t
platform_extension_rule_append_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	(void)cache;
	(void)tool_name;
	if (args_out) {
		*args_out = NULL;
	}
	return 0;
}

size_t
platform_extension_rule_remove_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	(void)cache;
	(void)tool_name;
	if (args_out) {
		*args_out = NULL;
	}
	return 0;
}

size_t
platform_extension_rule_prepend_args_for_utility(struct xcinfocache *cache, const char *tool_name, char ***args_out)
{
	(void)cache;
	(void)tool_name;
	if (args_out) {
		*args_out = NULL;
	}
	return 0;
}

size_t
platform_extension_rule_env_for_utility(struct xcinfocache *cache, const char *tool_name, char ***entries_out)
{
	(void)cache;
	(void)tool_name;
	if (entries_out) {
		*entries_out = NULL;
	}
	return 0;
}
#endif

char *
cltools_lookup_boot_system_sdk(const char *developer_dir)
{
	char *platform_dev;
	const char *search_dir;
	char *product_version;
	char *first_dot;
	char *second_dot;
	char *sdk_key;
	char *found;
	struct stat st;

	platform_dev = msprintf("%s/Platforms/MacOSX.platform/Developer", developer_dir);
	search_dir = developer_dir;
	if (!stat(platform_dev, &st)) {
		search_dir = platform_dev;
	}
	product_version = (char *)_cltools_lookup_property_in_path("/", "System/Library/CoreServices/SystemVersion.plist", "ProductVersion", NULL);
	if (!product_version) {
		warning("unable to determine the version of the host OS", developer_dir);
		found = NULL;
		goto fallback;
	}
	first_dot = strchr(product_version, '.');
	if (first_dot) {
		second_dot = strchr(first_dot + 1, '.');
		if (second_dot) {
			*second_dot = '\0';
		}
	}
	sdk_key = msprintf("%s%s", "macosx", product_version);
	free(product_version);
	found = cltools_lookup_sdk_by_key(search_dir, sdk_key);
	if (!found && strcmp(search_dir, "/Library/Developer/CommandLineTools")) {
		found = cltools_lookup_sdk_by_key("/Library/Developer/CommandLineTools", sdk_key);
	}
	free(sdk_key);

fallback:
	if (!found) {
		found = cltools_lookup_sdk_by_key(search_dir, "macosx");
	}
	free(platform_dev);
	if (!found) {
		error("unable to locate a suitable SDK for the system");
	}
	return found;
}

char *
cltools_lookup_sdk_by_key(const char *developer_dir, char *sdk_key)
{
	char *sdk_dir;
	DIR *dir;
	struct dirent **entries;
	int count;
	int i;
	char *best_path;
	char *best_version;

	sdk_dir = msprintf("%s/%s", developer_dir, "SDKs");
	dir = opendir(sdk_dir);
	if (!dir) {
		free(sdk_dir);
		return NULL;
	}
	count = scandir(sdk_dir, &entries, NULL, alphasort);
	if (count <= 0) {
		closedir(dir);
		free(sdk_dir);
		if (count >= 0) {
			free(entries);
		}
		return NULL;
	}

	best_path = NULL;
	best_version = NULL;
	for (i = 0; i != count; ++i) {
		char *settings_path;
		char *sdk_path;
		const char *is_base;
		const char *canonical;
		const char *build_name;
		const char *version;
		struct stat st;

		if (!strendswith(entries[i]->d_name, ".sdk")) {
			goto next;
		}
		settings_path = msprintf("%s/%s/SDKSettings.plist", sdk_dir, entries[i]->d_name);
		if (stat(settings_path, &st)) {
			free(settings_path);
			goto next;
		}
		free(settings_path);

		sdk_path = msprintf("%s/%s", sdk_dir, entries[i]->d_name);
		is_base = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "IsBaseSDK", NULL);
		if (!is_base) {
			is_base = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "isBaseSDK", NULL);
			if (!is_base) {
				free(sdk_path);
				goto next;
			}
		}
		if (strcmp(is_base, "YES")) {
			free((void *)is_base);
			free(sdk_path);
			goto next;
		}
		free((void *)is_base);

		canonical = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "CanonicalName", NULL);
		if (!canonical) {
			free(sdk_path);
			goto next;
		}
		if (!strcmp(sdk_key, canonical)) {
			free((void *)canonical);
			best_path = sdk_path;
			goto done;
		}
		free((void *)canonical);

		build_name = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "CanonicalNameForBuildSettings", NULL);
		if (!build_name) {
			build_name = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "PLATFORM_NAME", "DefaultProperties");
			if (!build_name) {
				free(sdk_path);
				goto next;
			}
		}
		if (strcmp(build_name, sdk_key)) {
			free((void *)build_name);
			free(sdk_path);
			goto next;
		}
		free((void *)build_name);

		version = _cltools_lookup_property_in_path(sdk_path, "SDKSettings.plist", "Version", NULL);
		if (version && (!best_version || sdk_version_is_gt(version, best_version))) {
			free(best_path);
			best_path = sdk_path;
			best_version = (char *)version;
		} else {
			free((void *)version);
			free(sdk_path);
		}

next:
		free(entries[i]);
	}

done:
	for (; i != count; ++i) {
		free(entries[i]);
	}
	free(entries);
	closedir(dir);
	free(sdk_dir);
	return best_path;
}
