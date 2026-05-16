#include <dlfcn.h>
#include <string.h>

#include "internal.h"

#if !TARGET_OS_OSX && ENABLE_CONFIG

typedef char *(*xcselect_get_config_string_fn)(const char *key);
typedef size_t (*xcselect_get_config_strings_fn)(const char *key, char ***values_out);
typedef char **(*xcselect_get_config_keys_with_prefix_fn)(const char *prefix, size_t *count_out);
typedef char *(*xcselect_get_config_signature_fn)(void);
typedef bool (*xcselect_config_get_bool_fn)(const char *value);

static struct {
	dispatch_once_t once_token;
	void *handle;
	xcselect_get_config_string_fn get_config_string;
	xcselect_get_config_strings_fn get_config_strings;
	xcselect_get_config_keys_with_prefix_fn get_config_keys_with_prefix;
	xcselect_get_config_signature_fn get_config_signature;
	xcselect_config_get_bool_fn config_get_bool;
} xcselect_config_bridge = {0};

static void *
xcselect_config_bridge_open_candidate(const char *path)
{
	if (!path || !*path) {
		return NULL;
	}
	return dlopen(path, RTLD_LOCAL | RTLD_LAZY);
}

static void *
xcselect_config_bridge_open_sibling(void)
{
	Dl_info info;
	char path[MAXPATHLEN];
	char *tail;

	if (!dladdr((const void *)&xcselect_config_bridge_open_sibling, &info) || !info.dli_fname || !*info.dli_fname) {
		return NULL;
	}
	strlcpy(path, info.dli_fname, sizeof(path));
	tail = strrchr(path, '/');
	if (!tail) {
		return NULL;
	}
	*tail = '\0';
	strlcat(path, "/libxcselect.dylib", sizeof(path));
	return xcselect_config_bridge_open_candidate(path);
}

static void
xcselect_config_bridge_initialize(void)
{
	void *handle;
	const char *developer_dir;
	char path[MAXPATHLEN];

	handle = xcselect_config_bridge_open_sibling();
	if (!handle) {
		developer_dir = getenv("DEVELOPER_DIR");
		if (developer_dir && *developer_dir) {
			snprintf(path, sizeof(path), "%s/usr/lib/libxcselect.dylib", developer_dir);
			handle = xcselect_config_bridge_open_candidate(path);
		}
	}
#if !TARGET_OS_OSX
	if (!handle) {
		handle = xcselect_config_bridge_open_candidate("/var/jb/usr/lib/libxcselect.dylib");
	}
#endif
	if (!handle) {
		handle = xcselect_config_bridge_open_candidate("./libxcselect.dylib");
	}
	if (!handle) {
		handle = xcselect_config_bridge_open_candidate("libxcselect.dylib");
	}
	if (!handle) {
		handle = xcselect_config_bridge_open_candidate("/usr/lib/libxcselect.dylib");
	}
	if (!handle) {
		return;
	}

	*(void **)(&xcselect_config_bridge.get_config_string) = dlsym(handle, "xcselect_get_config_string");
	*(void **)(&xcselect_config_bridge.get_config_strings) = dlsym(handle, "xcselect_get_config_strings");
	*(void **)(&xcselect_config_bridge.get_config_keys_with_prefix) = dlsym(handle, "xcselect_get_config_keys_with_prefix");
	*(void **)(&xcselect_config_bridge.get_config_signature) = dlsym(handle, "xcselect_get_config_signature");
	*(void **)(&xcselect_config_bridge.config_get_bool) = dlsym(handle, "xcselect_config_get_bool");
	if (!xcselect_config_bridge.get_config_string
	    || !xcselect_config_bridge.get_config_strings
	    || !xcselect_config_bridge.get_config_keys_with_prefix
	    || !xcselect_config_bridge.get_config_signature
	    || !xcselect_config_bridge.config_get_bool) {
		dlclose(handle);
		xcselect_config_bridge.get_config_string = NULL;
		xcselect_config_bridge.get_config_strings = NULL;
		xcselect_config_bridge.get_config_keys_with_prefix = NULL;
		xcselect_config_bridge.get_config_signature = NULL;
		xcselect_config_bridge.config_get_bool = NULL;
		return;
	}

	xcselect_config_bridge.handle = handle;
}

static void
xcselect_config_bridge_ensure_loaded(void)
{
	dispatch_once(&xcselect_config_bridge.once_token, ^{
		xcselect_config_bridge_initialize();
	});
}

char *
xcselect_get_config_string(const char *key)
{
#if ENABLE_CONFIG
	xcselect_config_bridge_ensure_loaded();
	if (xcselect_config_bridge.get_config_string) {
		return xcselect_config_bridge.get_config_string(key);
	}
#else
	(void)key;
#endif
	return NULL;
}

size_t
xcselect_get_config_strings(const char *key, char ***values_out)
{
#if ENABLE_CONFIG
	xcselect_config_bridge_ensure_loaded();
	if (xcselect_config_bridge.get_config_strings) {
		return xcselect_config_bridge.get_config_strings(key, values_out);
	}
#else
	(void)key;
	(void)values_out;
#endif
	if (values_out) {
		*values_out = NULL;
	}
	return 0;
}

char **
xcselect_get_config_keys_with_prefix(const char *prefix, size_t *count_out)
{
#if ENABLE_CONFIG
	xcselect_config_bridge_ensure_loaded();
	if (xcselect_config_bridge.get_config_keys_with_prefix) {
		return xcselect_config_bridge.get_config_keys_with_prefix(prefix, count_out);
	}
#else
	(void)prefix;
#endif
	if (count_out) {
		*count_out = 0;
	}
	return NULL;
}

char *
xcselect_get_config_signature(void)
{
#if ENABLE_CONFIG
	xcselect_config_bridge_ensure_loaded();
	if (xcselect_config_bridge.get_config_signature) {
		return xcselect_config_bridge.get_config_signature();
	}
#endif
	return strdup("");
}

bool
xcselect_config_get_bool(const char *value)
{
#if ENABLE_CONFIG
	xcselect_config_bridge_ensure_loaded();
	if (xcselect_config_bridge.config_get_bool) {
		return xcselect_config_bridge.config_get_bool(value);
	}
#else
	(void)value;
#endif
	return false;
}

#endif
