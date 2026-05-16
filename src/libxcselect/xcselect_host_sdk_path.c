#include <xcselect.h>
#include <dispatch/dispatch.h>

XC_EXPORT
errno_t xcselect_host_sdk_path(xcselect_host_sdk_policy_t sdk_policy,
                               char * __nullable * __nonnull path)
{
#if !TARGET_OS_OSX
#if ENABLE_PLATFORM_EXTENSIONS
	char path_dev[MAXPATHLEN];
	char path_xcrun[MAXPATHLEN];
	bool was_environment, was_cltools, was_default;
	void *open_xcrun;
	char *(*xcrun_resolve_host_sdk_path)(char *developer_dir, const char *sdk_name);

	if (!path || sdk_policy - XCSELECT_HOST_SDK_POLICY_MATCHING_PREFERRED > XCSELECT_HOST_SDK_POLICY_MATCHING_ONLY)
		return EINVAL;
	if (!xcselect_get_developer_dir_path(path_dev, MAXPATHLEN, &was_environment, &was_cltools, &was_default))
		return ENOENT;

	path_join(path_xcrun, MAXPATHLEN, path_dev, "usr/lib/libxcrun.dylib");
	open_xcrun = dlopen(path_xcrun, RTLD_LAZY);
	if (!open_xcrun) {
		return ENOENT;
	}
	xcrun_resolve_host_sdk_path = dlsym(open_xcrun, "xcrun_resolve_host_sdk_path");
	if (!xcrun_resolve_host_sdk_path) {
		dlclose(open_xcrun);
		return ENOENT;
	}
	(void)sdk_policy;
	*path = xcrun_resolve_host_sdk_path(path_dev, getenv("SDKROOT"));
	dlclose(open_xcrun);
	return *path ? 0 : ENOENT;
#else
	(void)sdk_policy;
	if (!path || sdk_policy - XCSELECT_HOST_SDK_POLICY_MATCHING_PREFERRED > XCSELECT_HOST_SDK_POLICY_MATCHING_ONLY)
		return EINVAL;
	*path = NULL;
	return ENOENT;
#endif
#else
	errno_t result = EINVAL;
	if (!path || sdk_policy - XCSELECT_HOST_SDK_POLICY_MATCHING_PREFERRED > XCSELECT_HOST_SDK_POLICY_MATCHING_ONLY)
		return result;

	char *sdkroot_env = getenv("SDKROOT");
	if (sdkroot_env != NULL) {
		*path = sdkroot_env;
		return 0;
	}

	char *matching_sdk = NULL;
	char *latest_sdk = NULL;
	char **sdk_paths = calloc(0x40, sizeof(char *));
	char path_dev[MAXPATHLEN];
	char *sdkroot = NULL;
	unsigned long sdk_count = 0;
	bool was_environment, was_cltools, was_default;
	long host_major = osversion_major();

	if (xcselect_get_developer_dir_path(path_dev, MAXPATHLEN, &was_environment, &was_cltools, &was_default) && !was_cltools) {
		asprintf(&sdkroot, "%s/Platforms/MacOSX.platform/Developer/SDKs", path_dev);
		sdk_count = sdks_at_path(sdkroot, sdk_paths, 64);
		free(sdkroot);
	}

	sdk_count += sdks_at_path("/Library/Developer/CommandLineTools/SDKs", sdk_paths + sdk_count, 64 - sdk_count);
	if (sdk_count != 0) {
		unsigned int latest_version = 0;
		for (unsigned long i = 0; i != sdk_count; ++i) {
			char *sdk_path = sdk_paths[i];
			char *tail = strrchr(sdk_path, '/');
			unsigned int sdk_version = 0;
			if (tail != NULL && strncmp("MacOSX10.", tail + 1, 9) == 0) {
				char *tmp = strdup(tail + 10);
				char *suffix = strchr(tmp, '.');
				if (suffix != NULL && strcmp(suffix, ".sdk") == 0) {
					*suffix = '\0';
					sdk_version = (unsigned int)strtol(tmp, NULL, 10);
				}
				free(tmp);
			}
			if (latest_sdk == NULL || sdk_version > latest_version) {
				latest_version = sdk_version;
				latest_sdk = sdk_path;
			}
			if (sdk_version == (unsigned int)host_major && matching_sdk == NULL) {
				matching_sdk = sdk_path;
			}
			if (sdk_path != latest_sdk && sdk_path != matching_sdk) {
				free(sdk_path);
			}
		}
	}

	free(sdk_paths);
	if (sdk_policy == XCSELECT_HOST_SDK_POLICY_MATCHING_PREFERRED) {
		*path = matching_sdk != NULL ? matching_sdk : latest_sdk;
		if (*path != matching_sdk) {
			free(matching_sdk);
		}
	} else if (sdk_policy == XCSELECT_HOST_SDK_POLICY_MATCHING_ONLY) {
		*path = matching_sdk;
	} else {
		*path = latest_sdk;
		if (*path != matching_sdk) {
			free(matching_sdk);
		}
	}
	if (*path != latest_sdk) {
		free(latest_sdk);
	}
	result = *path == NULL ? ENOENT : 0;
	return result;
#endif
}
