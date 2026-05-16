#include <xcselect.h>
#include <string.h>

XC_EXPORT
bool xcselect_developer_dir_matches_path(const char *developer_dir, const char *path) {
#if ENABLE_CONFIG && !TARGET_OS_OSX
	char *always_match = xcselect_get_config_string("compat:developer_dir_always_match");
	if (!always_match) {
		always_match = xcselect_get_config_string("developer_dir_always_match");
	}
	if (always_match && xcselect_config_get_bool(always_match)) {
		return true;
	}
#endif
#if !TARGET_OS_OSX
#if ENABLE_PLATFORM_EXTENSIONS
	char str[MAXPATHLEN];
	bool ignored;

	if (!developer_dir) {
		if (!xcselect_get_developer_dir_path(str, sizeof(str), &ignored, &ignored, &ignored)) {
			return false;
		}
		developer_dir = str;
	}
	return xcselect_non_osx_root_matches_path(developer_dir, path);
#else
	(void)developer_dir;
	(void)path;
	return false;
#endif
#else
	char str[1024];
	if (developer_dir) {
		strlcpy(str, developer_dir, MAXPATHLEN);
	} else {
		bool ignoringPool;
		if (!xcselect_get_developer_dir_path(str, 1024, &ignoringPool, &ignoringPool, &ignoringPool)) {
			return false;
		}
	}
	size_t len = strlen(str);
	if (!len) return false;
	for (char *i = &str[len - 1]; i > str; *i-- = 0 ) {
		if (*i != '/') break;
	}
	len = strlen(str);
	if (str_endswith(str, ".app/Contents/Developer")) {
		str[len - 19] = 0;
	}
	len = strlen(str);
	if (path && strlen(path) >= len) {
		return strncmp(str, path, len) == 0;
	}
	return false;
#endif
}
