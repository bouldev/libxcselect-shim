// buffer input & output (plz allocate a memory area instead of assign one)
// buffer_size size of memory area buffer
// was_environment out
// was_cltools out
// was_default out
// result bool
/*
Usage of bool*:
e.g.
void aaa(bool *out);
...
bool outval;
aaa(&outval);
// outval should be set by aaa.

*/
#include <xcselect.h>
#include <fcntl.h>

static void set_was_cltools_from_path(const char *path, bool *was_cltools)
{
	char *tail = strrchr(path, '/');
	*was_cltools = tail != NULL && strcmp(tail + 1, "CommandLineTools") == 0;
}

XC_EXPORT
bool xcselect_get_developer_dir_path(char *buffer, int buffer_size, bool *was_environment, bool *was_cltools, bool *was_default) {
#if !TARGET_OS_OSX
#if ENABLE_PLATFORM_EXTENSIONS
	char *devdir;

	*was_cltools = false;
	*was_default = false;
	devdir = getenv("DEVELOPER_DIR");
	if (devdir && *devdir) {
		*was_environment = true;
		if (!xcselect_non_osx_normalize_developer_root(devdir, buffer, (size_t)buffer_size)) {
			return false;
		}
		if (strcmp(buffer, devdir) != 0) {
			setenv("DEVELOPER_DIR", buffer, 1);
		}
		return true;
	}
	*was_environment = false;
	*was_default = true;
	return xcselect_non_osx_default_developer_root(buffer, (size_t)buffer_size);
#else
	(void)buffer;
	(void)buffer_size;
	*was_environment = false;
	*was_cltools = false;
	*was_default = false;
	return false;
#endif
#else
	*was_cltools = 0;
	*was_default = 0;
	char *devdir = getenv("DEVELOPER_DIR");
	if (devdir && *devdir) {
		if (xcselect_find_developer_contents_from_path(devdir, buffer, buffer_size, was_cltools)) {
			if (strcmp(buffer, devdir) != 0) {
				setenv("DEVELOPER_DIR", buffer, 1);
			}
		} else {
			strlcpy(buffer, devdir, buffer_size);
		}
		*was_environment = true;
		return true;
	}
	bool out = false;
	*was_environment = false;
	if (get_developer_dir_from_symlink("/var/db/xcode_select_link", buffer, buffer_size, &out) ||
		get_developer_dir_from_symlink("/usr/share/xcode-select/xcode_dir_link", buffer, buffer_size, &out)) {
		if (out) {
			set_was_cltools_from_path(buffer, was_cltools);
			return true;
		}
		return false;
	}
	char fn[1024];
	strlcpy(fn, "/usr/share/xcode-select/xcode_dir_path", sizeof(fn));
	int fd = open(fn, 0);
	if (fd == -1) {
		if (errno != ENOENT) {
			if (errno == 13) {
				fwrite("xcode-select: error: invalid permissions for data file\n", 55, 1, stderr);
			} else {
				fprintf(stderr, "xcode-select: error: unable to open data file (%s)\n", strerror(errno));
			}
			return false;
		}
	} else {
		ssize_t rsize = read(fd, buffer, buffer_size - 1);
		if (rsize < 0) {
			fprintf(stderr, "xcode-select: error: unable to read data file (%s)\n", strerror(errno));
			close(fd);
			return false;
		}
		if (rsize && ((buffer[rsize - 1] != '\n') || (--rsize, rsize))) {
				buffer[rsize] = 0;
				close(fd);
				set_was_cltools_from_path(buffer, was_cltools);
				return true;
		}
		close(fd);
	}
	*was_default = true;
	if (path_is_dir("/Applications/Xcode.app")) {
		strlcpy(buffer, "/Applications/Xcode.app/Contents/Developer", buffer_size);
		return true;
	}
	strlcpy(buffer, "/Library/Developer/CommandLineTools", buffer_size);
	if (path_is_dir(buffer)) {
		*was_cltools = true;
		return true;
	}
	if (path_is_dir("/Applications/Xcode-beta.app")) {
		strlcpy(buffer, "/Applications/Xcode-beta.app/Contents/Developer", buffer_size);
		return true;
	}
	return false;
#endif
}
