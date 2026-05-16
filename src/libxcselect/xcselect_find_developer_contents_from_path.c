#include <xcselect.h>

XC_EXPORT
bool xcselect_find_developer_contents_from_path(char * __nonnull path, char *buffer, size_t buffer_size, bool *was_cltools) {
#if !TARGET_OS_OSX
#if ENABLE_PLATFORM_EXTENSIONS
	*was_cltools = false;
	return xcselect_non_osx_find_developer_root_for_path(path, buffer, buffer_size);
#else
	(void)path;
	(void)buffer;
	(void)buffer_size;
	*was_cltools = false;
	return false;
#endif
#else
	char str[MAXPATHLEN];
	if (*path == '/') {
		strlcpy(str, path, MAXPATHLEN);
	} else {
		getcwd(str, MAXPATHLEN);
		path_append(str, MAXPATHLEN, path);
	}
	for (char *i = str + strlen(str) - 1; i > str && *i == '/'; --i) {
		*i = 0;
	}

	char joined_path[MAXPATHLEN];
	if ((*(unsigned short *)str == '/') || (path_join(joined_path, MAXPATHLEN, str, "mach_kernel"), path_exists(joined_path))) {
		path_join(buffer, buffer_size, str, "Library/Developer/CommandLineTools");
		if (path_contains_xcrun(buffer)) {
			*was_cltools = true;
			return true;
		}
		return false;
	}

	char *tail = strrchr(str, '/');
	if (tail && strcmp(tail + 1, "CommandLineTools") == 0) {
		strlcpy(buffer, str, buffer_size);
		if (path_contains_xcrun(buffer)) {
			*was_cltools = true;
			return true;
		}
		return false;
	}

	path_join(buffer, buffer_size, str, "Contents/Developer");
	if (path_is_dir(buffer)) {
		*was_cltools = false;
		return true;
	}
	if (path_contains_xcrun(str)) {
		strlcpy(buffer, str, buffer_size);
		*was_cltools = false;
		return true;
	}
	path_join(buffer, buffer_size, str, "Xcode.app/Contents/Developer");
	if (path_is_dir(buffer)) {
		*was_cltools = false;
		return true;
	}
	return false;
#endif
}
