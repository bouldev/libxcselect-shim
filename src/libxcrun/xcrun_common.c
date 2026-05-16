#define _DARWIN_C_SOURCE

#include <errno.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include "internal.h"

void
PrintUsageAndExit(int ret)
{
	FILE *stderrp;
	const char *progname;

	stderrp = stderr;
	progname = getprogname();
	fprintf(stderrp, "Usage: %s [options] <tool name> ... arguments ...\n", progname);
	fputc('\n', stderrp);
	fwrite(
	    "Find and execute the named command line tool from the active developer\n"
	    "directory.\n"
	    "\n"
	    "The active developer directory can be set using `xcode-select`, or via the\n"
	    "DEVELOPER_DIR environment variable. See the xcrun and xcode-select manual\n"
	    "pages for more information.\n",
	    0x104uLL,
	    1uLL,
	    stderrp);
	fputc('\n', stderrp);
	fwrite("Options:\n", 9uLL, 1uLL, stderrp);
	fprintf(stderrp, "  %-*s %s\n", 27, "-h, --help", "show this help message and exit");
	fprintf(stderrp, "  %-*s %s\n", 27, "--version", "show the xcrun version");
	fprintf(stderrp, "  %-*s %s\n", 27, "-v, --verbose", "show verbose logging output");
	fprintf(stderrp, "  %-*s %s\n", 27, "--sdk <sdk name>", "find the tool for the given SDK name");
	fprintf(stderrp, "  %-*s %s\n", 27, "--toolchain <name>", "find the tool for the given toolchain");
	fprintf(stderrp, "  %-*s %s\n", 27, "-l, --log", "show commands to be executed (with --run)");
	fprintf(stderrp, "  %-*s %s\n", 27, "-f, --find", "only find and print the tool path");
	fprintf(stderrp, "  %-*s %s\n", 27, "-r, --run", "find and execute the tool (the default behavior)");
	fprintf(stderrp, "  %-*s %s\n", 27, "-n, --no-cache", "do not use the lookup cache");
	fprintf(stderrp, "  %-*s %s\n", 27, "-k, --kill-cache", "invalidate all existing cache entries");
	fprintf(stderrp, "  %-*s %s\n", 27, "--show-sdk-path", "show selected SDK install path");
	fprintf(stderrp, "  %-*s %s\n", 27, "--show-sdk-version", "show selected SDK version");
	fprintf(stderrp, "  %-*s %s\n", 27, "--show-sdk-build-version", "show selected SDK build version");
	fprintf(stderrp, "  %-*s %s\n", 27, "--show-sdk-platform-path", "show selected SDK platform path");
	fprintf(stderrp, "  %-*s %s\n", 27, "--show-sdk-platform-version", "show selected SDK platform version");
	exit(ret);
}

void
note(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	diagnostic("note", fmt, ap);
	va_end(ap);
}

int
diagnostic(const char *prefix, const char *fmt, va_list ap)
{
	fprintf(stderr, "%s: %s: ", getprogname(), prefix);
	vfprintf(stderr, fmt, ap);
	return fputc('\n', stderr);
}

void
warning(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	diagnostic("warning", fmt, ap);
	va_end(ap);
}

void
error(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	diagnostic("error", fmt, ap);
	va_end(ap);
}

int
syserror(const char *fmt, ...)
{
	int saved_errno;
	va_list ap;

	saved_errno = errno;
	va_start(ap, fmt);
	fprintf(stderr, "%s: error: ", getprogname());
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fprintf(stderr, " (errno=%s)\n", strerror(saved_errno));
	return saved_errno;
}

bool
strstartswith(const char *str, const char *prefix)
{
	if (!str || !prefix) {
		return false;
	}
	return strncmp(str, prefix, strlen(prefix)) == 0;
}

bool
strendswith(const char *str, const char *suffix)
{
	size_t str_len;
	size_t suffix_len;

	if (!str || !suffix) {
		return false;
	}

	str_len = strlen(str);
	suffix_len = strlen(suffix);
	if (str_len < suffix_len) {
		return false;
	}

	return memcmp(str + (str_len - suffix_len), suffix, suffix_len) == 0;
}

bool
path_is_executable_file(char *path)
{
	struct stat st;

	return path && *path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

char *
path_clean_copy(char *path)
{
	size_t len;

	if (!path) {
		return NULL;
	}
	len = strlen(path);
	if (len >= 2) {
		while (len > 1) {
			unsigned char ch = (unsigned char)path[len - 1];
			if (ch > '/' || ((1ULL << ch) & 0x800000002400ULL) == 0) {
				break;
			}
			--len;
			if (len <= 1) {
				len = 1;
				break;
			}
		}
	}
	return strndup(path, len);
}

void
path_append(char *path, const char *suffix)
{
	size_t len;

	len = strlen(path);
	if (len && path[len - 1] != '/' && len + 1 <= 0x3ff) {
		path[len] = '/';
		path[len + 1] = '\0';
	}
	strlcat(path, suffix, 0x400uLL);
}

char *
path_escape_shell_copy(char *path)
{
	static const char *safe = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-+./,";
	size_t len;
	char *out;
	char *dst;
	const unsigned char *src;

	if (!path) {
		return NULL;
	}
	if (!*path) {
		return strdup("''");
	}
	len = strlen(path);
	out = malloc(2 * len + 1);
	if (!out) {
		return NULL;
	}
	dst = out;
	src = (const unsigned char *)path;
	do {
		if (!index(safe, *src)) {
			*dst++ = '\\';
		}
		*dst++ = (char)*src;
	} while (*src++);
	return out;
}

char *
msprintf(char *fmt, ...)
{
	char *out;
	va_list ap;

	out = NULL;
	va_start(ap, fmt);
	vasprintf(&out, fmt, ap);
	va_end(ap);
	return out;
}

char *
util_find_executable_in_paths_string(const char *tool_name, char *path_string)
{
	char *segment_end;
	int segment_len;
	char *candidate;

	do {
		segment_end = strchr(path_string, ':');
		segment_len = segment_end ? (int)(segment_end - path_string) : (int)strlen(path_string);
		if (*path_string == '/') {
			candidate = msprintf("%.*s/%s", segment_len, path_string, tool_name);
			if (path_is_executable_file(candidate) && !is_path_xcrun_shim(candidate)) {
				return candidate;
			}
			free(candidate);
		}
		path_string = segment_end + 1;
	} while (segment_end);
	return NULL;
}

bool
util_get_bool_from_environment(const char *env)
{
	char *value = getenv(env);
	if (!value) {
		return false;
	}
	if ((unsigned char)value[0] - '0' <= 0x3e) {
		return ((0x3fffffffbffffffeULL >> (value[0] - '0')) & 1U) != 0;
	}
	return true;
}

void
append_env(const char *name, const char *suffix)
{
	char *old_value;
	const char *prefix;
	char *new_value;

	old_value = getenv(name);
	prefix = old_value ? ":" : "";
	asprintf(&new_value, "%s%s%s", old_value ? old_value : "", prefix, suffix);
	setenv(name, new_value, 1);
	free(new_value);
}

void
xcrun_call_manpath_iter_with_prefix(const char *prefix, void *iterator_block)
{
	struct stat st;
	char path[MAXPATHLEN];

	if (prefix && *prefix == '/') {
		strlcpy(path, prefix, sizeof(path));
		path_append(path, "usr/local/share/man");
		if (!stat(path, &st)) {
			((void (^)(const char *))iterator_block)(path);
		}
		strlcpy(path, prefix, sizeof(path));
		path_append(path, "usr/share/man");
		((void (^)(const char *))iterator_block)(path);
	}
}

bool
sdk_version_is_gt(const char *lhs, const char *rhs)
{
	char *lhs_end;
	char *rhs_end;
	long lhs_num;
	long rhs_num;

	while (1) {
		lhs_num = strtol(lhs, &lhs_end, 10);
		rhs_num = strtol(rhs, &rhs_end, 10);
		if (lhs_end == lhs) {
			return false;
		}
		if (rhs_end == rhs) {
			return true;
		}
		if (lhs_num != rhs_num) {
			return lhs_num > rhs_num;
		}
		lhs = (*lhs_end == '.') ? lhs_end + 1 : lhs_end;
		rhs = (*rhs_end == '.') ? rhs_end + 1 : rhs_end;
	}
}
