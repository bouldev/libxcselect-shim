#include "common.h"

#include <mach-o/dyld.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <unistd.h>

#if ENABLE_CONFIG
#include "../../xcselect_config_internal.h"
#endif

typedef struct installondemand_localized_entry {
	const char *key;
	const char *value;
} installondemand_localized_entry;

static CFDictionaryRef g_loctable;
static char g_exec_dir[MAXPATHLEN];
static installondemand_localized_entry g_fallbacks[] = {
	{ "prompt.title", "The \"%s\" command requires the \"%s\" package. Would you like to install now?" },
	{ "prompt.subtitle", "By installing, command will be run:\n%s" },
	{ "prompt.install_options.title", "The \"%s\" command requires the \"%s\" package." },
	{ "prompt.install_options.subtitle", "Choose how you would like to continue.\nCommand:\n%s" },
	{ "prompt.xcode_only.title", "The \"%s\" command requires Xcode." },
	{ "prompt.xcode_only.subtitle", "This tool is provided by Xcode and is not available from Command Line Tools on this platform." },
	{ "prompt.unavailable_tool.title", "The \"%s\" command is not available on this platform." },
	{ "prompt.unavailable_tool.subtitle", "No package is known to provide this Command Line Tools command." },
	{ "prompt.unknown_tool.title", "The \"%s\" command is not a known developer tool." },
	{ "prompt.unknown_tool.subtitle", "No package is known to provide this command. Check the tool name, or install the required package manually." },
	{ "prompt.root_auth.title", "Authentication is required to continue." },
	{ "prompt.root_auth.subtitle", "Please authenticate as root to install the \"%s\" package." },
	{ "prompt.root_auth.prompt", "Password for root: " },
	{ "prompt.root_auth.failed", "Authentication failed." },
	{ "prompt.root_auth.unavailable", "Authentication is not available in this session." },
	{ "prompt.localauth.reason", "Authenticate to install command line tools" },
	{ "button.cancel", "Cancel" },
	{ "button.install_now", "Install Now" },
	{ "button.open_package_manager", "Open in Package Manager" },
	{ "button.copy_command", "Copy Command" },
	{ "button.more_options", "More Options" },
	{ "button.go_back", "Go Back" },
	{ NULL, NULL }
};

const char *installondemand_service_name(void)
{
	const char *override = getenv("INSTALLONDEMAND_SERVICE_NAME");
	const char *xpc_service_name = getenv("XPC_SERVICE_NAME");

	if (override && override[0] != '\0') {
		return override;
	}
	if (xpc_service_name && xpc_service_name[0] != '\0') {
		return xpc_service_name;
	}
	return INSTALLONDEMAND_SERVICE_NAME;
}

const char *installondemand_executable_path(void)
{
	static char exec_path[MAXPATHLEN];
	uint32_t exec_path_size = sizeof(exec_path);

	if (exec_path[0] != '\0') {
		return exec_path;
	}
	if (_NSGetExecutablePath(exec_path, &exec_path_size) == 0) {
		return exec_path;
	}
	return INSTALLONDEMAND_EXEC_PATH;
}

const char *installondemand_uiopen_path(void)
{
	const char *override = getenv("INSTALLONDEMAND_UIOPEN");
	if (override && override[0] != '\0') {
		return override;
	}
	if (access("/var/jb/usr/bin/uiopen", X_OK) == 0) {
		return "/var/jb/usr/bin/uiopen";
	}
	if (access("/usr/bin/uiopen", X_OK) == 0) {
		return "/usr/bin/uiopen";
	}
	return NULL;
}

const char *installondemand_apt_path(void)
{
	const char *override = getenv("INSTALLONDEMAND_APT");
	if (override && override[0] != '\0') {
		return override;
	}
	if (access("/var/jb/usr/bin/apt", X_OK) == 0) {
		return "/var/jb/usr/bin/apt";
	}
	if (access("/usr/bin/apt", X_OK) == 0) {
		return "/usr/bin/apt";
	}
	if (access("/var/jb/usr/bin/apt-get", X_OK) == 0) {
		return "/var/jb/usr/bin/apt-get";
	}
	if (access("/usr/bin/apt-get", X_OK) == 0) {
		return "/usr/bin/apt-get";
	}
	return NULL;
}

const char *installondemand_su_path(void)
{
	const char *override = getenv("INSTALLONDEMAND_SU");
	if (override && override[0] != '\0') {
		return override;
	}
	if (access("/var/jb/usr/bin/su", X_OK) == 0) {
		return "/var/jb/usr/bin/su";
	}
	if (access("/usr/bin/su", X_OK) == 0) {
		return "/usr/bin/su";
	}
	return NULL;
}

bool installondemand_allow_direct_install(void)
{
#if ENABLE_CONFIG
	char *value;

	value = xcselect_get_config_string("global:ios_allow_direct_install");
	if (!value) {
		value = xcselect_get_config_string("global:allow_direct_install");
	}
	if (!value) {
		return false;
	}
	return xcselect_config_get_bool(value);
#else
	return false;
#endif
}

static void installondemand_load_loctable(void)
{
	char exec_path[MAXPATHLEN];
	uint32_t exec_path_size = sizeof(exec_path);
	char loctable_path[MAXPATHLEN];
	FILE *f;
	long length;
	UInt8 *bytes;
	CFDataRef data;
	CFPropertyListRef plist;

	if (g_loctable) {
		return;
	}
	memset(exec_path, 0, sizeof(exec_path));
	if (_NSGetExecutablePath(exec_path, &exec_path_size) != 0) {
		return;
	}
	strlcpy(g_exec_dir, exec_path, sizeof(g_exec_dir));
	for (char *cursor = g_exec_dir + strlen(g_exec_dir); cursor >= g_exec_dir; cursor--) {
		if (*cursor == '/') {
			*cursor = '\0';
			break;
		}
	}
	snprintf(loctable_path, sizeof(loctable_path), "%s/Localizable.loctable", g_exec_dir);
	f = fopen(loctable_path, "rb");
	if (!f) {
		return;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return;
	}
	length = ftell(f);
	if (length <= 0 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return;
	}
	bytes = (UInt8 *)malloc((size_t)length);
	if (!bytes) {
		fclose(f);
		return;
	}
	if (fread(bytes, 1, (size_t)length, f) != (size_t)length) {
		free(bytes);
		fclose(f);
		return;
	}
	fclose(f);
	data = CFDataCreate(kCFAllocatorDefault, bytes, length);
	free(bytes);
	if (!data) {
		return;
	}
	plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data, 0, NULL, NULL);
	CFRelease(data);
	if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
		if (plist) {
			CFRelease(plist);
		}
		return;
	}
	g_loctable = (CFDictionaryRef)plist;
}

const char *installondemand_localized_string(const char *key, const char *fallback)
{
	static char buffer[1024];
	CFStringRef cf_key;
	CFTypeRef entry;
	CFStringRef lang_key;
	CFTypeRef localized;
	size_t i;

	installondemand_load_loctable();
	if (g_loctable) {
		cf_key = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
		if (cf_key) {
			entry = CFDictionaryGetValue(g_loctable, cf_key);
			if (entry && CFGetTypeID(entry) == CFDictionaryGetTypeID()) {
				lang_key = CFSTR("en");
				localized = CFDictionaryGetValue((CFDictionaryRef)entry, lang_key);
				if (localized && CFGetTypeID(localized) == CFStringGetTypeID() &&
					CFStringGetCString((CFStringRef)localized, buffer, sizeof(buffer), kCFStringEncodingUTF8)) {
					CFRelease(cf_key);
					return buffer;
				}
			}
			CFRelease(cf_key);
		}
	}
	if (fallback) {
		return fallback;
	}
	for (i = 0; g_fallbacks[i].key; i++) {
		if (strcmp(g_fallbacks[i].key, key) == 0) {
			return g_fallbacks[i].value;
		}
	}
	return "";
}
