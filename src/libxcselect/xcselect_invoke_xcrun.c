#include <xcselect.h>

extern int _xpc_runtime_is_app_sandboxed(void);

XC_EXPORT
void xcselect_invoke_xcrun(const char *tool_name, int argc, char *argv[], bool require_xcode) {
	if (_xpc_runtime_is_app_sandboxed()) {
		fwrite("xcrun: error: cannot be used within an App Sandbox.\n", 52, 1, stderr);
		exit(1);
	}
	bool was_environment, was_cltools, was_default;
	char path_dev[MAXPATHLEN], path_xcrun_lib[MAXPATHLEN], path_xcrun_bin[MAXPATHLEN];
	if (xcselect_get_developer_dir_path(path_dev, MAXPATHLEN, &was_environment, &was_cltools, &was_default) != 0) {
		if (was_cltools && require_xcode) {
			fprintf(stderr,"xcode-select: error: tool '%s' requires Xcode, but active developer directory '%s' is a command line tools instance\n", tool_name, path_dev);
		} else {
			if (tool_name) unsetenv("xcrun_log");
			path_join(path_xcrun_lib, MAXPATHLEN, path_dev, "usr/lib/libxcrun.dylib");
			if (path_exists(path_xcrun_lib)) {
				xcselect_invoke_xcrun_via_library(path_xcrun_lib, tool_name, argc, argv, path_dev);
			}
			path_join(path_xcrun_bin, MAXPATHLEN, path_dev, "usr/bin/xcrun");
			if (!is_path_xcrun_shim(path_xcrun_bin)) {
				int xc_argc = argc + (tool_name != NULL);
				char **xc_argv = malloc(8 * (xc_argc + 2));
				*xc_argv = path_xcrun_bin;
				if (tool_name) {
					xc_argv[1] = (char *)tool_name;
				}
				if (argc) {
					int remaining = argc;
					int index = (tool_name != NULL) + 1;
					do {
						xc_argv[index++] = *argv++;
						--remaining;
					} while (remaining);
				}
				xc_argv[xc_argc + 1] = 0;
				xcselect_invoke_xcrun_via_binary(path_xcrun_bin, xc_argv, path_dev, was_environment);
			}
			fprintf(stderr, "xcode-select: error: malformed developer path (\"%s\")\n", path_dev);
		}
	} else {
		if (tool_name != NULL) {
			path_join(path_xcrun_lib, MAXPATHLEN, "/usr/libexec/DeveloperTools", tool_name);
			if (path_exists(path_xcrun_lib)) {
				char **v11 = malloc(8 * (argc + 2));
				*v11 = path_xcrun_lib;
				if (argc) {
					memcpy(v11 + 1, argv, 8 * argc);
				}
				v11[argc + 1] = 0;
				execv(path_xcrun_lib, v11);
				fprintf(stderr, "xcrun: error: unable to exec %s (%s).\n", path_xcrun_lib, strerror(errno));
				exit(1);
			}
			tool_name = getprogname();
		} else {
			tool_name = "xcrun";
		}
		if (xcselect_trigger_install_request(tool_name)) {
			fwrite("xcode-select: note: No developer tools were found, requesting install.\nIf developer tools are located at a non-default location on disk, use `sudo xcode-select --switch path/to/Xcode.app` to specify the Xcode that you wish to use for command line developer tools, and cancel the installation dialog.\nSee `man xcode-select` for more details.\n", 341, 1, stderr);
		} else {
			fwrite("xcode-select: error: No developer tools were found and no install could be requested (perhaps no UI is present).\nIf developer tools are located at a non-default location on disk, use `sudo xcode-select --switch path/to/Xcode.app` to specify the Xcode that you wish to use for command line developer tools.\nUse `xcode-select --install` to install the standalone command line developer tools, or visit http://adc.apple.com to download Xcode or the standalone command line tools installation package.\nSee `man xcode-select` for more details.\n", 539, 1, stderr);
		}
	}
	exit(1);
}
