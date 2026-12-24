#include <fcntl.h>
#include <mach-o/dyld.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include "internal.h"

extern char **environ;
extern char *fparseln(FILE *stream, size_t *len, size_t *linecap, const char delim[3], int flags);

static XC_HIDDEN void *xcrun_unknown_utility_handler;

static bool
is_bni(void)
{
	static dispatch_once_t once;
	static bool retval;

	if (once != (dispatch_once_t)-1) {
		dispatch_once(&once, ^{
			struct stat st;

			retval = ((getenv("XBS_IS_CHROOTED")
				|| !stat("/AppleInternal/XBS/.isChrooted", &st)
				|| !stat("/BuildSupport/makeProject", &st)
				|| !stat("/BinaryCache", &st)
				|| getenv("XBS_REVISION")
				|| getenv("RC_XBS"))
			    && getenv("RC_BUILDIT") == NULL);
		});
	}

	return retval;
}

static uint32_t
host_version(const void *mh)
{
	static dispatch_once_t once;
	static uint32_t version;

	if (once != (dispatch_once_t)-1) {
		dispatch_once(&once, ^{
			version = UINT32_MAX;
			dyld_get_image_versions(mh, ^(int platform, uint32_t minos, uint32_t sdk) {
				(void)minos;
				if (platform == 1) {
					version = sdk;
				}
			});
		});
	}

	return version;
}

int
xcrun_main2(char *tool_name, int argc, char *argv[], char *developer_dir)
{
	char *value;
	bool find_mode;
	bool log_mode;
	struct xcinfocache *infocache;
	const char *show_sdk_property;
	bool show_manpaths;
	char *utility;
	char *arg;
	bool was_invoked_as_override;
	bool debug_log;
	bool is_xcode_utility;
	int ret;
	__block char *manpath;
	__block size_t manpath_capacity;
	char *existing_manpath;
	char *resolved_utility;
	char cwd[MAXPATHLEN];
	char signature_out[0x400];
	char cache_key_out[0x400];
	char *cache_key;
	char *cached_utility;
	char *real_sdkroot;
	char *real_developer_dir;
	const char *find_sdkroot;
	char *command;
	FILE *pipe;
	char *line;
	char *escaped_path;
	__block int min_deployment_target;
	const struct mach_header *image_header;
	char **utility_argv;
	int i;
	int fd;
	int parse_ok;
	uint32_t minimum_platform;
	char *escaped_sdkroot;
	char *escaped_utility;
	char *escaped_xcodebuild;
	char *escaped_xcodebuild_path;
	char *next_arg;
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	toolshim_resolution toolshim_resolution;
	bool toolshim_loaded;
	bool toolshim_alias_applied;
	char **toolshim_append_args;
	size_t toolshim_append_argc;
	size_t toolshim_append_index;
	char **toolshim_prepend_args;
	size_t toolshim_prepend_argc;
	size_t toolshim_prepend_index;
	char **toolshim_remove_args;
	size_t toolshim_remove_argc;
	size_t toolshim_remove_index;
#endif
#if !TARGET_OS_OSX
#if ENABLE_CONFIG
	char **configured_append_args;
	size_t configured_append_argc;
	size_t configured_append_index;
	char **configured_prepend_args;
	size_t configured_prepend_argc;
	size_t configured_prepend_index;
	char **configured_remove_args;
	size_t configured_remove_argc;
	size_t configured_remove_index;
	char **configured_env_entries;
	size_t configured_env_count;
	size_t configured_env_index;
#endif
#endif

	value = getenv("xcrun_find");
	if (value) {
		if ((unsigned char)value[0] - '0' <= 0x3e) {
			find_mode = ((0x3fffffffbffffffeULL >> (value[0] - '0')) & 1U) != 0;
		} else {
			find_mode = true;
		}
	} else {
		find_mode = false;
	}
	value = getenv("xcrun_log");
	if (value) {
		if ((unsigned char)value[0] - '0' <= 0x3e) {
			log_mode = ((0x3fffffffbffffffeULL >> (value[0] - '0')) & 1U) != 0;
		} else {
			log_mode = true;
		}
	} else {
		log_mode = false;
	}

	infocache = xcinfocache_create(developer_dir);
	if (!infocache) {
		exit(74);
	}
	show_manpaths = false;
	show_sdk_property = NULL;
	utility = NULL;
	was_invoked_as_override = tool_name != NULL;
	if (tool_name) {
		utility = tool_name;
		goto after_utility_check;
	}
	if (!argc) {
		goto usage_error;
	}

	do {
		arg = *argv;
		if (*arg == '-') {
			const char *option = (arg[1] == '-') ? arg + 2 : arg + 1;

			if (!strcmp(option, "sdk")) {
				if (!--argc) {
					error("argument to '%s' is missing", arg);
					goto usage_error;
				}
				++argv;
				xcinfocache_set_sdkroot(infocache, *argv);
			} else if (!strcmp(option, "toolchain")) {
				if (!--argc) {
					error("argument to '%s' is missing", arg);
					goto usage_error;
				}
				++argv;
				xcinfocache_set_toolchains(infocache, *argv);
			} else if (!strcmp(option, "h") || !strcmp(option, "help")) {
				PrintUsageAndExit(0);
			} else if (!strcmp(option, "version")) {
				fprintf(__stdoutp, "xcrun version %s.\n", XCRUN_VER);
				exit(0);
			} else if (!strcmp(option, "l") || !strcmp(option, "log")) {
				log_mode = true;
			} else if (!strcmp(option, "f") || !strcmp(option, "find")) {
				find_mode = true;
			} else if (!strcmp(option, "r") || !strcmp(option, "run")) {
				if (utility) {
					error("invalid argument '%s', cannot revert to \"run\" mode after specifying a utility name", arg);
					goto usage_error;
				}
				find_mode = false;
			} else if (!strcmp(option, "v") || !strcmp(option, "verbose")) {
				xcinfocache_set_verbose(infocache, true);
			} else if (!strcmp(option, "n") || !strcmp(option, "no-cache")) {
				xcinfocache_set_skip_cache(infocache, true);
			} else if (!strcmp(option, "k") || !strcmp(option, "kill-cache")) {
				xcinfocache_set_reset_cache(infocache, true);
			} else if (!strcmp(option, "show-cache-path")) {
				fprintf(__stdoutp, "%s\n", infocache->cache_path);
				return 0;
			} else if (!strcmp(option, "show-sdk-path")) {
				show_sdk_property = "Path";
			} else if (!strcmp(option, "show-sdk-version")) {
				show_sdk_property = "SDKVersion";
			} else if (!strcmp(option, "show-sdk-build-version")) {
				show_sdk_property = "ProductBuildVersion";
			} else if (!strcmp(option, "show-sdk-platform-path")) {
				show_sdk_property = "PlatformPath";
			} else if (!strcmp(option, "show-sdk-platform-version")) {
				show_sdk_property = "PlatformVersion";
			} else if (!strcmp(option, "show-manpaths")) {
				show_manpaths = true;
			} else if (*option) {
				error("unrecognized option: %s", arg);
				goto usage_error;
			} else {
				--argc;
				++argv;
				goto options_done;
			}
		} else {
			if (!find_mode) {
				goto options_done;
			}
			if (utility) {
				error("invalid argument '%s', cannot specify multiple utility names", arg);
				goto usage_error;
			}
			utility = strdup(arg);
		}
		++argv;
		--argc;
	} while (argc);

options_done:
	if (show_sdk_property || show_manpaths) {
		if (argc >= 1) {
			error("unexpected trailing argument '%s' with --show-sdk option", *argv);
			goto usage_error;
		}
	} else if (!find_mode) {
		if (utility) {
			assert(utility == 0 && "utility value should not be set");
		}
		if (argc >= 1 && !was_invoked_as_override) {
			utility = strdup(*argv);
			++argv;
			--argc;
		}
	} else if (argc >= 1) {
		if (utility) {
			error("invalid argument '%s', cannot specify multiple utility names", *argv);
			goto usage_error;
		}
		utility = strdup(*argv);
		if (argc != 1) {
			next_arg = argv[1];
			error("unexpected trailing argument '%s' in \"find\" mode", next_arg);
			goto usage_error;
		}
		++argv;
		--argc;
	}

	if (!utility && !show_sdk_property) {
		if (show_manpaths || infocache->reset_cache) {
			utility = NULL;
			show_sdk_property = NULL;
			goto after_utility_check;
		}
		error("no utility name specified");
		goto usage_error;
	}

after_utility_check:
	value = getenv("xcrun_debug_log");
	if (value) {
		if ((unsigned char)value[0] - '0' <= 0x3e) {
			debug_log = ((0x3fffffffbffffffeULL >> (value[0] - '0')) & 1U) != 0;
		} else {
			debug_log = true;
		}
	} else {
		debug_log = false;
	}
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	memset(&toolshim_resolution, 0, sizeof(toolshim_resolution));
	toolshim_loaded = false;
	toolshim_alias_applied = false;
#endif

	is_xcode_utility = xcinfocache_is_xcode_utility(utility);
	ret = xcinfocache_open_cache(infocache, debug_log, is_xcode_utility, true);
	if (ret) {
		return ret;
	}

	xcinfocache_resolve_sdkroot(infocache, utility, was_invoked_as_override);
	if (infocache->sdkroot_set) {
		setenv("SDKROOT", infocache->sdkroot, 1);
		if (infocache->sdkroot_resolved) {
			char *scan;
			char **scan_argv;
			bool no_std_system_inc;
			bool no_std_lib;

			scan = *argv;
			if (scan) {
				no_std_system_inc = false;
				no_std_lib = false;
				scan_argv = argv + 1;
				for (; scan; scan = *scan_argv++) {
					if (strstartswith(scan, "-isysroot")
					    || !strcmp(scan, "-sdk")
					    || strstartswith(scan, "-syslibroot")
					    || strstartswith(scan, "-Wl,-syslibroot")
					    || strstartswith(scan, "--sysroot")) {
						break;
					}
					if (strstr(scan, "-nostdsysteminc") || !strcmp(scan, "-nostdinc")) {
						no_std_system_inc = true;
					}
					if (!strcmp(scan, "-Z") || !strcmp(scan, "-Wl,-Z")) {
						no_std_lib = true;
					}
				}
				if (!scan) {
					if (!no_std_system_inc) {
						append_env("CPATH", "/usr/local/include");
					}
					if (!no_std_lib) {
						append_env("LIBRARY_PATH", "/usr/local/lib");
					}
				}
			} else {
				append_env("CPATH", "/usr/local/include");
				append_env("LIBRARY_PATH", "/usr/local/lib");
			}
		}
	}

	manpath = NULL;
	manpath_capacity = 0;
	if (infocache->db && !infocache->skip_cache) {
		cache_key = msprintf("%s|%s|%s|%s<manpath>",
		    infocache->sdkroot,
		    infocache->developer_dir,
		    infocache->profile ? infocache->profile : "",
		    infocache->toolchains ? infocache->toolchains : "");
		if (infocache->verbose) {
			note("database key is: %s", cache_key);
		}
		existing_manpath = diskstrmap_lookup(infocache->db, cache_key);
		free(cache_key);
		if (existing_manpath) {
			if (infocache->verbose) {
				note("lookup resolved in '%s' : '%s'", infocache->db->path, existing_manpath);
			}
			manpath = strdup(existing_manpath);
		}
	}
	if (!manpath) {
		xcrun_iter_manpaths(infocache->developer_dir, infocache->sdkroot, ^(const char *path) {
			size_t size;
			char *result;

			size = manpath_capacity + strlen(path) + 2;
			result = realloc(manpath, size);
			if (result) {
				if (manpath) {
					strlcat(result, path, size);
				} else {
					strlcpy(result, path, size);
				}
				strlcat(result, ":", size);
				manpath = result;
				manpath_capacity = size;
			}
		});
		if (manpath && infocache->db) {
			cache_key = msprintf("%s|%s|%s|%s<manpath>",
			    infocache->sdkroot,
			    infocache->developer_dir,
			    infocache->profile ? infocache->profile : "",
			    infocache->toolchains ? infocache->toolchains : "");
			diskstrmap_insert(infocache->db, cache_key, manpath);
			free(cache_key);
		}
	}
	if (manpath) {
		existing_manpath = getenv("MANPATH");
		if (existing_manpath) {
			size_t manpath_len;
			size_t size;
			char *joined;

			manpath_len = strlen(manpath);
			size = manpath_len + strlen(existing_manpath) + 1;
			joined = realloc(manpath, size);
			if (joined) {
				if (!manpath) {
					strlcpy(joined, manpath, size);
				}
				strlcat(joined, existing_manpath, size);
				manpath = joined;
			}
		}
		setenv("MANPATH", manpath, 1);
	}
	free(manpath);

	if (show_sdk_property) {
		const char *property = xcinfocache_lookup_sdk_property(infocache, show_sdk_property);
		if (property) {
			fprintf(__stdoutp, "%s\n", property);
			return 0;
		}
		error("unable to lookup item '%s' in SDK '%s'", show_sdk_property, infocache->sdkroot);
		return 1;
	}
	if (show_manpaths) {
		xcrun_iter_manpaths(infocache->developer_dir, infocache->sdkroot, ^(const char *path) {
			fprintf(__stdoutp, "%s\n", path);
		});
		return 0;
	}
	if (!utility) {
		if (!infocache->reset_cache) {
			assert(xcinfocache_get_reset_cache(infocache) && "unexpect missing utility name");
		}
		return 0;
	}

	if (infocache->verbose) {
		xcinfocache_note_variables(infocache);
		note("xcrun via %s (%s)", utility, getprogname());
	}
	#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	if (utility) {
		toolshim_loaded = toolshim_lookup(utility, &toolshim_resolution);
	}
	#endif

	if (*utility == '/') {
		resolved_utility = utility;
		goto have_resolved_utility;
	}
	if (strchr(utility, '/')) {
		if (!getcwd(cwd, sizeof(cwd))) {
			resolved_utility = NULL;
		} else {
			path_append(cwd, utility);
			resolved_utility = strdup(cwd);
		}
		if (!resolved_utility) {
			goto unknown_utility;
		}
		goto have_resolved_utility;
	}

	cache_key = msprintf("%s|%s|%s|%s|%s|%s",
	    utility,
	    infocache->sdkroot,
	    infocache->profile ? infocache->profile : "",
	    infocache->toolchains ? infocache->toolchains : "",
	    infocache->developer_dir,
	    infocache->toolchain_search_paths);
	if (infocache->verbose) {
		note("database key is: %s", cache_key);
	}
	if (infocache->db && !infocache->skip_cache) {
		cached_utility = diskstrmap_lookup(infocache->db, cache_key);
		if (cached_utility) {
			if (infocache->verbose) {
				note("lookup resolved in '%s' : '%s'", infocache->db->path, cached_utility);
			}
			if (extract_toolchain_signature(cached_utility, signature_out, cache_key_out)) {
				value = diskstrmap_lookup(infocache->db, cache_key_out);
				if (!value || strcmp(value, signature_out)) {
					if (infocache->verbose) {
						warning("cache result '%s' is in an out-of-date toolchain", cached_utility);
					}
					goto lookup_without_cache;
				}
			}
			if (path_is_executable_file(cached_utility) && !is_path_xcrun_shim(cached_utility)) {
				resolved_utility = strdup(cached_utility);
				goto found_utility;
			}
			if (infocache->verbose) {
				warning("cache result '%s' does not exist or isn't executable", cached_utility);
			}
		}
	}

lookup_without_cache:
	if (infocache->was_cltools) {
		resolved_utility = cltools_search_for_utility(infocache->developer_dir, utility);
		if (resolved_utility) {
			goto found_utility;
		}
		goto unknown_utility;
	}
#if !TARGET_OS_OSX
		if (ENABLE_PLATFORM_EXTENSIONS) {
			resolved_utility = platform_extension_search_for_utility(infocache, utility);
#if ENABLE_PLATFORM_EXTENSIONS
			if (!resolved_utility && toolshim_loaded && toolshim_resolution.exec_name
			    && strcmp(toolshim_resolution.exec_name, utility) != 0) {
				resolved_utility = platform_extension_search_for_utility(infocache, toolshim_resolution.exec_name);
				if (resolved_utility) {
					toolshim_alias_applied = true;
				}
			}
#endif
			if (resolved_utility) {
				goto found_utility;
			}
		goto unknown_utility;
	}
#endif
	if (xcinfocache_is_xcode_utility(utility)) {
		if (strcmp(utility, "xcodebuild")) {
			resolved_utility = msprintf("%s/usr/bin/%s", infocache->developer_dir, utility);
		} else {
			resolved_utility = infocache->path_of_xcodebuild;
		}
		goto found_utility;
	}

	find_sdkroot = infocache->sdkroot;
	if (*find_sdkroot == '/') {
		real_sdkroot = realpath(infocache->sdkroot, NULL);
		if (real_sdkroot) {
			real_developer_dir = realpath(infocache->developer_dir, NULL);
			if (real_developer_dir) {
				if (!strstartswith(real_sdkroot, real_developer_dir)) {
					find_sdkroot = "macosx";
				}
				free(real_developer_dir);
			} else {
				syserror("Failed to determine realpath of '%s'", infocache->developer_dir);
			}
			free(real_sdkroot);
		} else {
			syserror("Failed to determine realpath of '%s'", infocache->sdkroot);
			real_developer_dir = realpath(infocache->developer_dir, NULL);
			if (real_developer_dir) {
				free(real_developer_dir);
			} else {
				syserror("Failed to determine realpath of '%s'", infocache->developer_dir);
			}
		}
	}

	escaped_xcodebuild = path_escape_shell_copy(infocache->path_of_xcodebuild);
	escaped_sdkroot = path_escape_shell_copy((char *)find_sdkroot);
	escaped_utility = path_escape_shell_copy(utility);
	command = msprintf("%s -sdk %s -find %s 2> /dev/null", escaped_xcodebuild, escaped_sdkroot, escaped_utility);
	if (infocache->verbose) {
		note("looking up with '%s'", command);
	}
	pipe = popen(command, "r");
	if (!pipe) {
		syserror("unable to launch '%s'", command);
		free(command);
		goto unknown_utility;
	}
	line = fparseln(pipe, NULL, NULL, NULL, 0);
	ret = pclose(pipe);
	if (ret) {
		syserror("sh -c '%s' failed with exit code %d: %s", command, ret, line ? line : "(null)");
		free(command);
		goto unknown_utility;
	}
	if (line && *line) {
		if (infocache->verbose) {
			escaped_path = path_escape_shell_copy(line);
			note("lookup resolved with 'xcodebuild -find' to '%s'", escaped_path);
		}
		resolved_utility = path_clean_copy(line);
		if (!is_path_xcrun_shim(resolved_utility)) {
			free(command);
			goto found_utility;
		}
		if (infocache->verbose) {
			note("xcodebuild resolved path (%s) is an xcrun sim, falling back on internal implementaion to locate '%s'.",
			    resolved_utility,
			    utility);
		}
		resolved_utility = cltools_search_for_utility(infocache->developer_dir, utility);
		if (resolved_utility) {
			free(command);
			goto found_utility;
		}
		error("Failed to locate '%s'.", utility);
		free(command);
		goto unknown_utility;
	}
	escaped_xcodebuild_path = path_escape_shell_copy(infocache->path_of_xcodebuild);
	error("%s didn't return any data", escaped_xcodebuild_path);
	free(command);
	goto unknown_utility;

found_utility:
	if (cache_key && infocache->db) {
		diskstrmap_insert(infocache->db, cache_key, resolved_utility);
		if (extract_toolchain_signature(resolved_utility, signature_out, cache_key_out)) {
			diskstrmap_insert(infocache->db, cache_key_out, signature_out);
		}
	}
	free(cache_key);
	cache_key = NULL;

	have_resolved_utility:
		resolved_utility = strdup(resolved_utility);
		if (find_mode) {
			puts(resolved_utility);
			fflush(__stdoutp);
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
			toolshim_resolution_clear(&toolshim_resolution);
#endif
			return 0;
		}

	min_deployment_target = INT_MAX;
	if (!is_bni() && !getenv("SYSTEM_VERSION_COMPAT")) {
		fd = open(resolved_utility, O_RDONLY);
		if (fd >= 0) {
			parse_ok = parse_macho_iterate_slices_fd(fd, resolved_utility, ^int(const struct fat_arch *fat_arch, const void *mh) {
				(void)fat_arch;
				dyld_get_image_versions(mh, ^(int dyld_platform, uint32_t minos, uint32_t sdk) {
					(void)minos;
					if (dyld_platform == 1 && min_deployment_target > (int)sdk) {
						min_deployment_target = (int)sdk;
					}
				});
				return 1;
			});
			close(fd);
			if (parse_ok && min_deployment_target != INT_MAX) {
				minimum_platform = (uint32_t)min_deployment_target;
				image_header = dyld_image_header_containing_address((const void *)&dyld_image_header_containing_address);
				if (minimum_platform > host_version(image_header)) {
					escaped_path = path_escape_shell_copy(resolved_utility);
					error("unable to execute utility \"%s\" because it requires a newer version of macOS.", escaped_path);
					exit(70);
				}
			}
		}
	}

	utility_argv = malloc(sizeof(char *) * (argc + 2));
	utility_argv[0] = strdup(resolved_utility);
	for (i = 0; i < argc; ++i) {
		utility_argv[i + 1] = argv[i];
	}
	utility_argv[argc + 1] = NULL;

#if !TARGET_OS_OSX
#if ENABLE_PLATFORM_EXTENSIONS
	toolshim_append_args = NULL;
	toolshim_append_argc = 0;
	toolshim_prepend_args = NULL;
	toolshim_prepend_argc = 0;
	toolshim_remove_args = NULL;
	toolshim_remove_argc = 0;
	if (toolshim_loaded && (toolshim_alias_applied
	    || !toolshim_resolution.exec_name
	    || strcmp(toolshim_resolution.exec_name, utility) == 0)) {
		toolshim_prepend_argc = toolshim_resolution.prepend_argc;
		toolshim_prepend_args = toolshim_resolution.prepend_args;
		toolshim_resolution.prepend_args = NULL;
		toolshim_resolution.prepend_argc = 0;
		toolshim_remove_argc = toolshim_resolution.remove_argc;
		toolshim_remove_args = toolshim_resolution.remove_args;
		toolshim_resolution.remove_args = NULL;
		toolshim_resolution.remove_argc = 0;
		toolshim_append_argc = toolshim_resolution.append_argc;
		toolshim_append_args = toolshim_resolution.append_args;
		toolshim_resolution.append_args = NULL;
		toolshim_resolution.append_argc = 0;
	}
	if (toolshim_prepend_argc) {
		char **new_argv = calloc((size_t)argc + toolshim_prepend_argc + 2, sizeof(char *));
		if (new_argv) {
			new_argv[0] = utility_argv[0];
			for (toolshim_prepend_index = 0; toolshim_prepend_index < toolshim_prepend_argc; toolshim_prepend_index++) {
				new_argv[1 + toolshim_prepend_index] = toolshim_prepend_args[toolshim_prepend_index];
			}
			for (i = 0; i < argc; ++i) {
				new_argv[1 + toolshim_prepend_argc + i] = utility_argv[i + 1];
			}
			new_argv[1 + toolshim_prepend_argc + argc] = NULL;
			free(utility_argv);
			utility_argv = new_argv;
			argc += (int)toolshim_prepend_argc;
		}
		free(toolshim_prepend_args);
	}
	if (toolshim_remove_argc) {
		int write_index = 1;

		for (i = 1; utility_argv[i]; ++i) {
			bool keep = true;
			bool remove_following_value = false;

			for (toolshim_remove_index = 0; toolshim_remove_index < toolshim_remove_argc; toolshim_remove_index++) {
				if (!strcmp(utility_argv[i], toolshim_remove_args[toolshim_remove_index])) {
					keep = false;
					if (utility_argv[i][0] == '-' && utility_argv[i][1] != '\0' &&
					    utility_argv[i + 1] && utility_argv[i + 1][0] != '-') {
						remove_following_value = true;
					}
					break;
				}
			}
			if (keep) {
				utility_argv[write_index++] = utility_argv[i];
			} else if (remove_following_value) {
				++i;
			}
		}
		utility_argv[write_index] = NULL;
		argc = write_index - 1;
		free(toolshim_remove_args);
	}
#endif
#if ENABLE_CONFIG
	configured_append_args = NULL;
	configured_append_argc = 0;
	configured_prepend_args = NULL;
	configured_prepend_argc = 0;
	configured_remove_args = NULL;
	configured_remove_argc = 0;
	configured_env_entries = NULL;
	configured_env_count = 0;
	if (ENABLE_PLATFORM_EXTENSIONS && utility) {
		configured_prepend_argc = platform_extension_rule_prepend_args_for_utility(infocache, utility, &configured_prepend_args);
		configured_remove_argc = platform_extension_rule_remove_args_for_utility(infocache, utility, &configured_remove_args);
		configured_append_argc = platform_extension_rule_append_args_for_utility(infocache, utility, &configured_append_args);
		configured_env_count = platform_extension_rule_env_for_utility(infocache, utility, &configured_env_entries);
	}
	if (configured_prepend_argc) {
		char **new_argv = calloc((size_t)argc + configured_prepend_argc + 2, sizeof(char *));
		if (new_argv) {
			new_argv[0] = utility_argv[0];
			for (configured_prepend_index = 0; configured_prepend_index < configured_prepend_argc; configured_prepend_index++) {
				new_argv[1 + configured_prepend_index] = configured_prepend_args[configured_prepend_index];
			}
			for (i = 0; i < argc; ++i) {
				new_argv[1 + configured_prepend_argc + i] = utility_argv[i + 1];
			}
			new_argv[1 + configured_prepend_argc + argc] = NULL;
			free(utility_argv);
			utility_argv = new_argv;
			argc += (int)configured_prepend_argc;
		}
		free(configured_prepend_args);
	}
	if (configured_remove_argc) {
		int write_index = 1;

		for (i = 1; utility_argv[i]; ++i) {
			bool keep = true;
			bool remove_following_value = false;

			for (configured_remove_index = 0; configured_remove_index < configured_remove_argc; configured_remove_index++) {
				if (!strcmp(utility_argv[i], configured_remove_args[configured_remove_index])) {
					keep = false;
					if (utility_argv[i][0] == '-' && utility_argv[i][1] != '\0' &&
					    utility_argv[i + 1] && utility_argv[i + 1][0] != '-') {
						remove_following_value = true;
					}
					break;
				}
			}
			if (keep) {
				utility_argv[write_index++] = utility_argv[i];
			} else if (remove_following_value) {
				++i;
			}
		}
		utility_argv[write_index] = NULL;
		argc = write_index - 1;
		free(configured_remove_args);
	}
	if (!configured_append_argc && ENABLE_PLATFORM_EXTENSIONS && infocache->toolchains && *infocache->toolchains && utility) {
		char key[1024];
		const char *sdk_selector;

		sdk_selector = (infocache->requested_sdkroot && *infocache->requested_sdkroot)
		    ? infocache->requested_sdkroot
		    : infocache->sdkroot;

		if (sdk_selector && *sdk_selector) {
			snprintf(key, sizeof(key), "toolchain:%s:append_arg.%s[%s]", infocache->toolchains, utility, sdk_selector);
			configured_append_argc = xcselect_get_config_strings(key, &configured_append_args);
		}
		if (!configured_append_argc) {
			snprintf(key, sizeof(key), "toolchain:%s:append_arg.%s", infocache->toolchains, utility);
			configured_append_argc = xcselect_get_config_strings(key, &configured_append_args);
		}
	}
	if (configured_append_argc) {
		char **new_argv = calloc((size_t)argc + configured_append_argc + 2, sizeof(char *));
		if (new_argv) {
			new_argv[0] = utility_argv[0];
			for (i = 0; i < argc; ++i) {
				new_argv[i + 1] = utility_argv[i + 1];
			}
			for (configured_append_index = 0; configured_append_index < configured_append_argc; configured_append_index++) {
				new_argv[argc + 1 + configured_append_index] = configured_append_args[configured_append_index];
			}
			new_argv[argc + 1 + configured_append_argc] = NULL;
			free(utility_argv);
			utility_argv = new_argv;
			argc += (int)configured_append_argc;
		}
		free(configured_append_args);
	}
	if (configured_env_count) {
		for (configured_env_index = 0; configured_env_index < configured_env_count; configured_env_index++) {
			char *value_key;
			char *env_name;
			char *env_value;

			value_key = configured_env_entries[configured_env_index];
			env_name = strstr(value_key, ":apply.env.");
			if (!env_name) {
				free(configured_env_entries[configured_env_index]);
				continue;
			}
			env_name += 11;
			env_value = xcselect_get_config_string(value_key);
			if (env_value) {
				setenv(env_name, env_value, 1);
			}
			free(configured_env_entries[configured_env_index]);
		}
		free(configured_env_entries);
	}
#endif
#if ENABLE_PLATFORM_EXTENSIONS
	if (toolshim_append_argc) {
		char **new_argv = calloc((size_t)argc + toolshim_append_argc + 2, sizeof(char *));
		if (new_argv) {
			new_argv[0] = utility_argv[0];
			for (i = 0; i < argc; ++i) {
				new_argv[i + 1] = utility_argv[i + 1];
			}
			for (toolshim_append_index = 0; toolshim_append_index < toolshim_append_argc; toolshim_append_index++) {
				new_argv[argc + 1 + toolshim_append_index] = toolshim_append_args[toolshim_append_index];
			}
			new_argv[argc + 1 + toolshim_append_argc] = NULL;
			free(utility_argv);
			utility_argv = new_argv;
			argc += (int)toolshim_append_argc;
		}
		free(toolshim_append_args);
	}
#endif
#endif

	if (log_mode) {
		if (infocache->sdkroot_set) {
			fprintf(__stderrp, "env SDKROOT=%s ", path_escape_shell_copy(infocache->sdkroot));
		}
		for (i = 0; utility_argv[i]; ++i) {
			fprintf(__stderrp, "%s%s", i ? " " : "", path_escape_shell_copy(utility_argv[i]));
		}
		fputc('\n', __stderrp);
	} else if (!infocache->verbose) {
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
		toolshim_resolution_clear(&toolshim_resolution);
#endif
		xcinfocache_free(infocache);
		execv(resolved_utility, utility_argv);
		syserror("can't exec '%s'", resolved_utility);
		wait(NULL);
		return 71;
	}
	fflush(__stdoutp);
	fflush(__stderrp);
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	toolshim_resolution_clear(&toolshim_resolution);
#endif
	xcinfocache_free(infocache);
	execv(resolved_utility, utility_argv);
	syserror("can't exec '%s'", resolved_utility);
	wait(NULL);
	return 71;

unknown_utility:
	if (!strncmp("svn", utility, 3)) {
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
		toolshim_resolution_clear(&toolshim_resolution);
#endif
		error("The subversion command line tools are no longer provided by Xcode.");
		exit(72);
	}
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	if (toolshim_loaded && toolshim_resolution.kind == TOOLSHIM_PROVIDER_PACKAGE
	    && toolshim_resolution.package_name && *toolshim_resolution.package_name) {
		error("Install the %s package to use %s.", toolshim_resolution.package_name, utility);
		if (!xcrun_unknown_utility_handler) {
			toolshim_resolution_clear(&toolshim_resolution);
			exit(72);
		}
	}
#endif
	if (xcrun_unknown_utility_handler) {
		escaped_path = path_escape_shell_copy(utility);
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
		toolshim_resolution_clear(&toolshim_resolution);
#endif
		((void (^)(const char *))xcrun_unknown_utility_handler)(escaped_path);
		exit(72);
	}
	escaped_path = path_escape_shell_copy(utility);
	error("unable to find utility \"%s\", not a developer tool or in PATH", escaped_path);
#if !TARGET_OS_OSX && ENABLE_PLATFORM_EXTENSIONS
	toolshim_resolution_clear(&toolshim_resolution);
#endif
	exit(72);

usage_error:
	PrintUsageAndExit(64);
}

XC_EXPORT
int
xcrun_main(char *tool_name, int argc, char *argv[], char *developer_dir)
{
	exit(xcrun_main2(tool_name, argc, argv, developer_dir));
}

XC_EXPORT
void *
xcrun_set_unknown_utility_handler(const void *block_invoke)
{
	void *result;

	result = Block_copy((void *)block_invoke);
	xcrun_unknown_utility_handler = result;
	return result;
}
