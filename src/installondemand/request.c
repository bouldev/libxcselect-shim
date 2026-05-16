#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

#include "../toolshim/toolshim.h"

static void copy_cfstring(CFDictionaryRef dict, const char *key, char *dest, size_t dest_size)
{
	CFStringRef cf_key;
	CFTypeRef value;

	if (!dest || dest_size == 0) {
		return;
	}
	dest[0] = '\0';
	if (!dict || !key) {
		return;
	}
	cf_key = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
	if (!cf_key) {
		return;
	}
	value = CFDictionaryGetValue(dict, cf_key);
	if (value && CFGetTypeID(value) == CFStringGetTypeID()) {
		CFStringGetCString((CFStringRef)value, dest, dest_size, kCFStringEncodingUTF8);
	}
	CFRelease(cf_key);
}

static bool env_value_present(const char *value)
{
	return value && value[0] != '\0';
}

static bool proc_info_for_pid(pid_t pid, struct kinfo_proc *info)
{
	int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, pid };
	size_t size = sizeof(*info);

	if (!info) {
		return false;
	}
	memset(info, 0, sizeof(*info));
	if (sysctl(mib, (u_int)(sizeof(mib) / sizeof(mib[0])), info, &size, NULL, 0) != 0) {
		return false;
	}
	return size >= sizeof(*info) && info->kp_proc.p_pid == pid;
}

static char *procargs_copy(pid_t pid, size_t *size_out)
{
	int mib[3] = { CTL_KERN, KERN_ARGMAX, 0 };
	int argmax = 0;
	size_t size = sizeof(argmax);
	char *buffer;

	if (!size_out) {
		return NULL;
	}
	*size_out = 0;
	if (sysctl(mib, 2, &argmax, &size, NULL, 0) != 0 || argmax <= 0) {
		return NULL;
	}
	buffer = malloc((size_t)argmax);
	if (!buffer) {
		return NULL;
	}
	mib[0] = CTL_KERN;
	mib[1] = KERN_PROCARGS2;
	mib[2] = pid;
	size = (size_t)argmax;
	if (sysctl(mib, 3, buffer, &size, NULL, 0) != 0 || size < sizeof(int)) {
		free(buffer);
		return NULL;
	}
	*size_out = size;
	return buffer;
}

static const char *procargs_find_env(const char *buffer, size_t size, const char *key)
{
	const char *cursor;
	const char *limit;
	size_t key_len;
	int argc = 0;
	int arg_index;

	if (!buffer || size <= sizeof(argc) || !key) {
		return NULL;
	}
	memcpy(&argc, buffer, sizeof(argc));
	if (argc < 0) {
		return NULL;
	}
	cursor = buffer + sizeof(argc);
	limit = buffer + size;
	key_len = strlen(key);

	while (cursor < limit && *cursor != '\0') {
		cursor++;
	}
	while (cursor < limit && *cursor == '\0') {
		cursor++;
	}
	for (arg_index = 0; arg_index < argc && cursor < limit; arg_index++) {
		cursor += strnlen(cursor, (size_t)(limit - cursor)) + 1;
	}
	while (cursor < limit && *cursor == '\0') {
		cursor++;
	}
	while (cursor < limit && *cursor != '\0') {
		size_t entry_len = strnlen(cursor, (size_t)(limit - cursor));
		if (entry_len > key_len && cursor[key_len] == '=' && strncmp(cursor, key, key_len) == 0) {
			return cursor + key_len + 1;
		}
		cursor += entry_len + 1;
	}
	return NULL;
}

static void set_origin_kind(installondemand_request *request, const char *kind)
{
	if (request && kind) {
		strlcpy(request->origin_kind, kind, sizeof(request->origin_kind));
	}
}

void installondemand_request_classify_origin(installondemand_request *request)
{
	pid_t pid;
	bool found_uikit = false;
	bool found_wayland = false;
	bool found_x11 = false;
	int depth;

	if (!request) {
		return;
	}
	request->origin_pid_verified = false;
	if (request->origin_pid[0] == '\0') {
		set_origin_kind(request, request->tty_path[0] != '\0' ? "tty" : "headless");
		return;
	}
	pid = (pid_t)strtol(request->origin_pid, NULL, 10);
	if (pid <= 1) {
		set_origin_kind(request, request->tty_path[0] != '\0' ? "tty" : "headless");
		return;
	}

	request->origin_kind[0] = '\0';
	for (depth = 0; pid > 1 && depth < 64; depth++) {
		struct kinfo_proc info;
		char *procargs = NULL;
		size_t procargs_size = 0;
		const char *ssh_connection;
		const char *ssh_client;
		const char *ssh_tty;
		const char *xpc_service_name;
		const char *display;
		const char *xauthority;
		const char *wayland_display;
		const char *xdg_runtime_dir;
		const char *xdg_session_type;
		pid_t ppid;

		if (!proc_info_for_pid(pid, &info)) {
			break;
		}
		if (depth == 0) {
			request->origin_pid_verified = true;
			snprintf(request->origin_uid, sizeof(request->origin_uid), "%u",
				(unsigned int)info.kp_eproc.e_ucred.cr_uid);
		}
		procargs = procargs_copy(pid, &procargs_size);
		ssh_connection = procargs_find_env(procargs, procargs_size, "SSH_CONNECTION");
		ssh_client = procargs_find_env(procargs, procargs_size, "SSH_CLIENT");
		ssh_tty = procargs_find_env(procargs, procargs_size, "SSH_TTY");
		xpc_service_name = procargs_find_env(procargs, procargs_size, "XPC_SERVICE_NAME");
		display = procargs_find_env(procargs, procargs_size, "DISPLAY");
		xauthority = procargs_find_env(procargs, procargs_size, "XAUTHORITY");
		wayland_display = procargs_find_env(procargs, procargs_size, "WAYLAND_DISPLAY");
		xdg_runtime_dir = procargs_find_env(procargs, procargs_size, "XDG_RUNTIME_DIR");
		xdg_session_type = procargs_find_env(procargs, procargs_size, "XDG_SESSION_TYPE");

		if (env_value_present(ssh_connection) || env_value_present(ssh_client) ||
			env_value_present(ssh_tty) || strcmp(info.kp_proc.p_comm, "sshd") == 0 ||
			strcmp(info.kp_proc.p_comm, "dropbear") == 0) {
			strlcpy(request->origin_kind, "ssh", sizeof(request->origin_kind));
			free(procargs);
			return;
		}
		if (!found_uikit && xpc_service_name && strncmp(xpc_service_name, "UIKitApplication:", 17) == 0) {
			found_uikit = true;
			snprintf(request->uikit_pid, sizeof(request->uikit_pid), "%d", pid);
			strlcpy(request->uikit_service_name, xpc_service_name, sizeof(request->uikit_service_name));
		}
		if (!found_wayland && (env_value_present(wayland_display) ||
			(xdg_session_type && strcmp(xdg_session_type, "wayland") == 0))) {
			found_wayland = true;
			if (wayland_display) {
				strlcpy(request->wayland_display, wayland_display, sizeof(request->wayland_display));
			}
			if (xdg_runtime_dir) {
				strlcpy(request->xdg_runtime_dir, xdg_runtime_dir, sizeof(request->xdg_runtime_dir));
			}
			if (xdg_session_type) {
				strlcpy(request->xdg_session_type, xdg_session_type, sizeof(request->xdg_session_type));
			}
		}
		if (!found_x11 && env_value_present(display)) {
			found_x11 = true;
			strlcpy(request->display, display, sizeof(request->display));
			if (xauthority) {
				strlcpy(request->xauthority, xauthority, sizeof(request->xauthority));
			}
		}
		ppid = info.kp_eproc.e_ppid;
		free(procargs);
		if (ppid <= 1 || ppid == pid) {
			break;
		}
		pid = ppid;
	}
	if (found_uikit) {
		strlcpy(request->origin_kind, "uikit", sizeof(request->origin_kind));
	} else if (found_wayland) {
		strlcpy(request->origin_kind, "wayland", sizeof(request->origin_kind));
	} else if (found_x11) {
		strlcpy(request->origin_kind, "x11", sizeof(request->origin_kind));
	} else if (request->tty_path[0] != '\0') {
		strlcpy(request->origin_kind, "tty", sizeof(request->origin_kind));
	} else {
		strlcpy(request->origin_kind, "headless", sizeof(request->origin_kind));
	}
}

bool installondemand_request_parse(CFDictionaryRef dict, installondemand_request *request)
{
	if (!dict || !request || CFGetTypeID(dict) != CFDictionaryGetTypeID()) {
		return false;
	}

	memset(request, 0, sizeof(*request));
	copy_cfstring(dict, "tool-name", request->tool_name, sizeof(request->tool_name));
	copy_cfstring(dict, "xcselect-origin-kind", request->origin_kind, sizeof(request->origin_kind));
	copy_cfstring(dict, "xcselect-origin-pid", request->origin_pid, sizeof(request->origin_pid));
	copy_cfstring(dict, "xcselect-origin-uid", request->origin_uid, sizeof(request->origin_uid));
	copy_cfstring(dict, "xcselect-origin-pgid", request->origin_pgid, sizeof(request->origin_pgid));
	copy_cfstring(dict, "xcselect-origin-sid", request->origin_sid, sizeof(request->origin_sid));
	copy_cfstring(dict, "xcselect-origin-cwd", request->origin_cwd, sizeof(request->origin_cwd));
	copy_cfstring(dict, "xcselect-has-tty", request->has_tty, sizeof(request->has_tty));
	copy_cfstring(dict, "xcselect-tty-path", request->tty_path, sizeof(request->tty_path));
	copy_cfstring(dict, "xcselect-tty-rdev", request->tty_rdev, sizeof(request->tty_rdev));
	copy_cfstring(dict, "xcselect-uikit-pid", request->uikit_pid, sizeof(request->uikit_pid));
	copy_cfstring(dict, "xcselect-uikit-service-name", request->uikit_service_name, sizeof(request->uikit_service_name));
	copy_cfstring(dict, "xcselect-display", request->display, sizeof(request->display));
	copy_cfstring(dict, "xcselect-xauthority", request->xauthority, sizeof(request->xauthority));
	copy_cfstring(dict, "xcselect-wayland-display", request->wayland_display, sizeof(request->wayland_display));
	copy_cfstring(dict, "xcselect-xdg-runtime-dir", request->xdg_runtime_dir, sizeof(request->xdg_runtime_dir));
	copy_cfstring(dict, "xcselect-xdg-session-type", request->xdg_session_type, sizeof(request->xdg_session_type));

	return request->tool_name[0] != '\0';
}

bool installondemand_resolve_package(const installondemand_request *request, installondemand_resolution *resolution)
{
	bool can_install_now;
	bool allow_direct_install;
	toolshim_resolution toolshim;

	if (!request || !resolution || request->tool_name[0] == '\0') {
		return false;
	}

	memset(resolution, 0, sizeof(*resolution));
	strlcpy(resolution->tool_name, request->tool_name, sizeof(resolution->tool_name));
	memset(&toolshim, 0, sizeof(toolshim));
	if (!toolshim_lookup(request->tool_name, &toolshim)) {
		strlcpy(resolution->status, "unknown-tool", sizeof(resolution->status));
		snprintf(resolution->title, sizeof(resolution->title),
			installondemand_localized_string("prompt.unknown_tool.title",
				"The \"%s\" command is not a known developer tool."),
			request->tool_name);
		strlcpy(resolution->subtitle,
			installondemand_localized_string("prompt.unknown_tool.subtitle",
				"No package is known to provide this command. Check the tool name, or install the required package manually."),
			sizeof(resolution->subtitle));
		resolution->available_actions = INSTALLONDEMAND_ACTION_CANCEL;
		return true;
	}
	if (toolshim.kind == TOOLSHIM_PROVIDER_XCODE_ONLY) {
		strlcpy(resolution->status, "xcode-only", sizeof(resolution->status));
		snprintf(resolution->title, sizeof(resolution->title),
			installondemand_localized_string("prompt.xcode_only.title",
				"The \"%s\" command requires Xcode."),
			request->tool_name);
		strlcpy(resolution->subtitle,
			installondemand_localized_string("prompt.xcode_only.subtitle",
				"This tool is provided by Xcode and is not available from Command Line Tools on this platform."),
			sizeof(resolution->subtitle));
		resolution->available_actions = INSTALLONDEMAND_ACTION_CANCEL;
		toolshim_resolution_clear(&toolshim);
		return true;
	}
	if (toolshim.kind == TOOLSHIM_PROVIDER_CLT_UNAVAILABLE) {
		strlcpy(resolution->status, "clt-unavailable", sizeof(resolution->status));
		snprintf(resolution->title, sizeof(resolution->title),
			installondemand_localized_string("prompt.unavailable_tool.title",
				"The \"%s\" command is not available on this platform."),
			request->tool_name);
		strlcpy(resolution->subtitle,
			installondemand_localized_string("prompt.unavailable_tool.subtitle",
				"No package is known to provide this Command Line Tools command."),
			sizeof(resolution->subtitle));
		resolution->available_actions = INSTALLONDEMAND_ACTION_CANCEL;
		toolshim_resolution_clear(&toolshim);
		return true;
	}
	if (toolshim.kind != TOOLSHIM_PROVIDER_PACKAGE || !toolshim.package_name || !*toolshim.package_name) {
		toolshim_resolution_clear(&toolshim);
		strlcpy(resolution->status, "unknown-tool", sizeof(resolution->status));
		snprintf(resolution->title, sizeof(resolution->title),
			installondemand_localized_string("prompt.unknown_tool.title",
				"The \"%s\" command is not a known developer tool."),
			request->tool_name);
		strlcpy(resolution->subtitle,
			installondemand_localized_string("prompt.unknown_tool.subtitle",
				"No package is known to provide this command. Check the tool name, or install the required package manually."),
			sizeof(resolution->subtitle));
		resolution->available_actions = INSTALLONDEMAND_ACTION_CANCEL;
		return true;
	}
	strlcpy(resolution->package_name, toolshim.package_name, sizeof(resolution->package_name));
	toolshim_resolution_clear(&toolshim);

	strlcpy(resolution->status, "suggest", sizeof(resolution->status));
	snprintf(resolution->install_command, sizeof(resolution->install_command), "apt install %s", resolution->package_name);
	snprintf(resolution->title, sizeof(resolution->title),
		installondemand_localized_string("prompt.install_options.title",
			"The \"%s\" command requires the \"%s\" package."),
		request->tool_name, resolution->package_name);
	snprintf(resolution->subtitle, sizeof(resolution->subtitle),
		installondemand_localized_string("prompt.install_options.subtitle",
			"Choose how you would like to continue.\nCommand:\n%s"),
		resolution->install_command);
	resolution->available_actions = INSTALLONDEMAND_ACTION_CANCEL;
	can_install_now = installondemand_apt_path() != NULL;
	allow_direct_install = installondemand_allow_direct_install();
	resolution->direct_install_enabled = allow_direct_install;
	resolution->install_auth_kind = INSTALLONDEMAND_AUTH_NONE;

	if (allow_direct_install && can_install_now && strcmp(request->origin_kind, "headless") != 0) {
		resolution->available_actions |= INSTALLONDEMAND_ACTION_INSTALL_NOW;
		resolution->interactive_frontend_supported = true;
		if (strcmp(request->origin_kind, "uikit") == 0) {
			resolution->install_auth_kind = INSTALLONDEMAND_AUTH_LOCALAUTH;
		} else {
			resolution->install_auth_kind = INSTALLONDEMAND_AUTH_ROOT;
		}
	}
	if (installondemand_package_manager_url_for_package(resolution->package_manager_url,
			sizeof(resolution->package_manager_url), resolution->package_name)) {
		resolution->package_manager_supported = true;
		resolution->available_actions |= INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER;
		resolution->interactive_frontend_supported = true;
	}
	if (strcmp(request->origin_kind, "headless") != 0) {
		resolution->available_actions |= INSTALLONDEMAND_ACTION_COPY_COMMAND;
	}

	return true;
}
