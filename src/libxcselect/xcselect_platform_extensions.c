#include <xcselect.h>

#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS

static void
xcselect_non_osx_absolutize_path(const char *path, char *buffer, size_t buffer_size)
{
	if (*path == '/') {
		strlcpy(buffer, path, buffer_size);
	} else {
		getcwd(buffer, (int)buffer_size);
		path_append(buffer, buffer_size, path);
	}
	for (char *tail = buffer + strlen(buffer) - 1; tail > buffer && *tail == '/'; --tail) {
		*tail = '\0';
	}
}

static bool
xcselect_non_osx_root_has_usr(const char *root)
{
	char path[MAXPATHLEN];

	if (strcmp(root, "/") == 0) {
		strlcpy(path, "/usr", sizeof(path));
	} else {
		path_join(path, sizeof(path), root, "usr");
	}
	return path_is_dir(path);
}

static bool
xcselect_non_osx_root_prefix_matches_path(const char *root, const char *path)
{
	size_t root_length;

	if (!root || !path || *path != '/') {
		return false;
	}
	if (strcmp(root, "/") == 0) {
		return true;
	}
	root_length = strlen(root);
	return strncmp(root, path, root_length) == 0 && (path[root_length] == '\0' || path[root_length] == '/');
}

XC_HIDDEN
bool xcselect_non_osx_normalize_developer_root(const char *path, char *buffer, size_t buffer_size)
{
	char absolute_path[MAXPATHLEN];
	char *usr_component;
	size_t prefix_length;

	if (!path || !*path) {
		return false;
	}
	xcselect_non_osx_absolutize_path(path, absolute_path, sizeof(absolute_path));
	if (xcselect_non_osx_root_has_usr(absolute_path)) {
		strlcpy(buffer, absolute_path, buffer_size);
		return true;
	}
	if (strcmp(absolute_path, "/usr") == 0 || strncmp(absolute_path, "/usr/", 5) == 0) {
		strlcpy(buffer, "/", buffer_size);
		return true;
	}
	usr_component = strstr(absolute_path + 1, "/usr/");
	if (!usr_component && str_endswith(absolute_path, "/usr")) {
		usr_component = absolute_path + strlen(absolute_path) - 4;
	}
	if (!usr_component) {
		return false;
	}
	prefix_length = (size_t)(usr_component - absolute_path);
	if (!prefix_length) {
		strlcpy(buffer, "/", buffer_size);
		return true;
	}
	if (prefix_length >= buffer_size) {
		return false;
	}
	memcpy(buffer, absolute_path, prefix_length);
	buffer[prefix_length] = '\0';
	return xcselect_non_osx_root_has_usr(buffer);
}

XC_HIDDEN
bool xcselect_non_osx_default_developer_root(char *buffer, size_t buffer_size)
{
#if ENABLE_CONFIG
	char *configured_path = xcselect_get_config_string("global:developer_root");
	if ((!configured_path || !*configured_path)) {
		configured_path = xcselect_get_config_string("ios:developer_dir");
	}
	if ((!configured_path || !*configured_path)) {
		configured_path = xcselect_get_config_string("ios.developer_dir");
	}
	if (configured_path && *configured_path && xcselect_non_osx_normalize_developer_root(configured_path, buffer, buffer_size)) {
		return true;
	}
#endif
#ifdef XCSELECT_DEFAULT_ROOT
	return xcselect_non_osx_normalize_developer_root(XCSELECT_DEFAULT_ROOT, buffer, buffer_size);
#else
	return xcselect_non_osx_normalize_developer_root("/var/jb", buffer, buffer_size)
	    || xcselect_non_osx_normalize_developer_root("/", buffer, buffer_size);
#endif
}

XC_HIDDEN
bool xcselect_non_osx_find_developer_root_for_path(const char *path, char *buffer, size_t buffer_size)
{
	char absolute_path[MAXPATHLEN];
	char default_root[MAXPATHLEN];

	if (xcselect_non_osx_normalize_developer_root(path, buffer, buffer_size)) {
		return true;
	}
	if (!path || !*path) {
		return false;
	}
	xcselect_non_osx_absolutize_path(path, absolute_path, sizeof(absolute_path));
	if (!xcselect_non_osx_default_developer_root(default_root, sizeof(default_root))) {
		return false;
	}
	if (!xcselect_non_osx_root_prefix_matches_path(default_root, absolute_path)) {
		return false;
	}
	strlcpy(buffer, default_root, buffer_size);
	return true;
}

XC_HIDDEN
bool xcselect_non_osx_root_matches_path(const char *developer_dir, const char *path)
{
	char normalized_root[MAXPATHLEN];
	char absolute_path[MAXPATHLEN];

	if (!xcselect_non_osx_normalize_developer_root(developer_dir, normalized_root, sizeof(normalized_root))) {
		return false;
	}
	if (!path || !*path) {
		return false;
	}
	xcselect_non_osx_absolutize_path(path, absolute_path, sizeof(absolute_path));
	return xcselect_non_osx_root_prefix_matches_path(normalized_root, absolute_path);
}

#endif
