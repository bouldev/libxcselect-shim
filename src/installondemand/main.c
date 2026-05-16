#include "common.h"

#include <CoreFoundation/CoreFoundation.h>
#include <errno.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct __CFUserNotification *InstallOnDemandCFUserNotificationRef;
typedef InstallOnDemandCFUserNotificationRef (*InstallOnDemandCFUserNotificationCreateFn)(CFAllocatorRef allocator, CFTimeInterval timeout, CFOptionFlags flags, SInt32 *error, CFDictionaryRef dictionary);
typedef SInt32 (*InstallOnDemandCFUserNotificationReceiveResponseFn)(InstallOnDemandCFUserNotificationRef userNotification, CFTimeInterval timeout, CFOptionFlags *responseFlags);
typedef int (*InstallOnDemandPAMKeybagUIAuthenticateFn)(const char *reason, const char *caller_name, const char *caller_icon_bundle, int caller_pid, int policy);

enum {
	INSTALLONDEMAND_CFUSER_NOTE_ALERT_LEVEL = 1,
	INSTALLONDEMAND_CFUSER_CANCEL_RESPONSE = 3
};

typedef enum installondemand_prompt_action {
	INSTALLONDEMAND_PROMPT_ACTION_CANCEL = 0,
	INSTALLONDEMAND_PROMPT_ACTION_INSTALL_NOW = 1,
	INSTALLONDEMAND_PROMPT_ACTION_OPEN_PACKAGE_MANAGER = 2,
	INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND = 3,
	INSTALLONDEMAND_PROMPT_ACTION_MORE_OPTIONS = 4,
	INSTALLONDEMAND_PROMPT_ACTION_GO_BACK = 5
} installondemand_prompt_action;

extern char **environ;

static int run_install_now(const char *package_name);
static int run_open_package_manager(const char *url);
static int run_copy_command(const installondemand_request *request, const installondemand_resolution *resolution);
static bool installondemand_authenticate_for_install(const installondemand_request *request,
	const installondemand_resolution *resolution, int tty_fd);

static void *installondemand_lookup_symbol(const char *symbol)
{
	return dlsym(RTLD_DEFAULT, symbol);
}

static bool executable_exists(const char *path)
{
	return path && access(path, X_OK) == 0;
}

static const char *installondemand_shell_path(void)
{
	if (executable_exists("/var/jb/usr/bin/sh")) {
		return "/var/jb/usr/bin/sh";
	}
	if (executable_exists("/bin/sh")) {
		return "/bin/sh";
	}
	if (executable_exists("/usr/bin/sh")) {
		return "/usr/bin/sh";
	}
	return "sh";
}

static bool find_executable_in_path(const char *name, char *dest, size_t dest_size)
{
	const char *path;
	const char *cursor;

	if (!name || name[0] == '\0' || !dest || dest_size == 0) {
		return false;
	}
	dest[0] = '\0';
	if (strchr(name, '/')) {
		if (executable_exists(name)) {
			strlcpy(dest, name, dest_size);
			return true;
		}
		return false;
	}
	path = getenv("PATH");
	if (!path || path[0] == '\0') {
		path = "/var/jb/usr/bin:/usr/bin:/bin:/usr/local/bin:/opt/X11/bin";
	}
	cursor = path;
	while (*cursor) {
		char dir[MAXPATHLEN];
		char candidate[MAXPATHLEN];
		const char *colon = strchr(cursor, ':');
		size_t len = colon ? (size_t)(colon - cursor) : strlen(cursor);

		if (len == 0) {
			strlcpy(dir, ".", sizeof(dir));
		} else {
			if (len >= sizeof(dir)) {
				len = sizeof(dir) - 1;
			}
			memcpy(dir, cursor, len);
			dir[len] = '\0';
		}
		snprintf(candidate, sizeof(candidate), "%s/%s", dir, name);
		if (executable_exists(candidate)) {
			strlcpy(dest, candidate, dest_size);
			return true;
		}
		if (!colon) {
			break;
		}
		cursor = colon + 1;
	}
	return false;
}

static bool find_first_executable(const char *const *names, char *dest, size_t dest_size)
{
	size_t i;

	if (!names) {
		return false;
	}
	for (i = 0; names[i]; i++) {
		if (find_executable_in_path(names[i], dest, dest_size)) {
			return true;
		}
	}
	return false;
}

static int write_all(int fd, const char *text)
{
	size_t remaining;
	const char *cursor;

	if (!text) {
		return 0;
	}
	remaining = strlen(text);
	cursor = text;
	while (remaining > 0) {
		ssize_t written = write(fd, cursor, remaining);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (written == 0) {
			return -1;
		}
		cursor += written;
		remaining -= (size_t)written;
	}
	return 0;
}

static int run_stdin_program(char *const argv[], const char *text)
{
	int fds[2];
	pid_t pid;
	int status = 0;

	if (!argv || !argv[0] || !text) {
		return 127;
	}
	if (pipe(fds) != 0) {
		return 126;
	}
	pid = fork();
	if (pid < 0) {
		close(fds[0]);
		close(fds[1]);
		return 126;
	}
	if (pid == 0) {
		close(fds[1]);
		dup2(fds[0], STDIN_FILENO);
		close(fds[0]);
		execv(argv[0], argv);
		_exit(126);
	}
	close(fds[0]);
	(void)write_all(fds[1], text);
	close(fds[1]);
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) {
			return 126;
		}
	}
	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	return 126;
}

static bool installondemand_switch_effective_user(const char *origin_uid, uid_t *saved_euid, gid_t *saved_egid)
{
	struct passwd *pw = NULL;
	unsigned long parsed_uid = 0;
	uid_t target_uid;
	gid_t target_gid;
	uid_t current_euid;
	gid_t current_egid;

	if (!origin_uid || origin_uid[0] == '\0' || !saved_euid || !saved_egid) {
		return false;
	}
	parsed_uid = strtoul(origin_uid, NULL, 10);
	target_uid = (uid_t)parsed_uid;
	pw = getpwuid(target_uid);
	target_gid = pw ? pw->pw_gid : (gid_t)target_uid;
	*saved_euid = geteuid();
	*saved_egid = getegid();
	current_euid = *saved_euid;
	current_egid = *saved_egid;
	if (current_euid == target_uid && current_egid == target_gid) {
		goto set_environment;
	}
	if (current_euid == 0 && pw && pw->pw_name && pw->pw_name[0] != '\0') {
		(void)initgroups(pw->pw_name, target_gid);
	}
	if (current_egid != target_gid && setegid(target_gid) != 0) {
		fprintf(stderr, "installondemand: setegid(%u) failed: %s\n",
			(unsigned int)target_gid, strerror(errno));
		return false;
	}
	if (current_euid != target_uid && seteuid(target_uid) != 0) {
		fprintf(stderr, "installondemand: seteuid(%u) failed: %s\n",
			(unsigned int)target_uid, strerror(errno));
		(void)setegid(*saved_egid);
		return false;
	}
set_environment:
	if (pw && pw->pw_name && pw->pw_name[0] != '\0') {
		(void)setenv("USER", pw->pw_name, 1);
		(void)setenv("LOGNAME", pw->pw_name, 1);
	}
	if (pw && pw->pw_dir && pw->pw_dir[0] != '\0') {
		(void)setenv("HOME", pw->pw_dir, 1);
	} else {
		(void)setenv("HOME", "/var/jb/var/mobile", 1);
	}
	return true;
}

static bool installondemand_become_origin_user(const char *origin_uid)
{
	struct passwd *pw = NULL;
	unsigned long parsed_uid = 0;
	uid_t target_uid;
	gid_t target_gid;

	if (!origin_uid || origin_uid[0] == '\0') {
		return false;
	}
	parsed_uid = strtoul(origin_uid, NULL, 10);
	target_uid = (uid_t)parsed_uid;
	pw = getpwuid(target_uid);
	target_gid = pw ? pw->pw_gid : (gid_t)target_uid;
	if (geteuid() == target_uid && getuid() == target_uid &&
		getegid() == target_gid && getgid() == target_gid) {
		goto set_environment;
	}
	if (pw && pw->pw_name && pw->pw_name[0] != '\0') {
		(void)initgroups(pw->pw_name, target_gid);
	}
	if (setgid(target_gid) != 0) {
		fprintf(stderr, "installondemand: setgid(%u) failed: %s\n",
			(unsigned int)target_gid, strerror(errno));
		return false;
	}
	if (setuid(target_uid) != 0) {
		fprintf(stderr, "installondemand: setuid(%u) failed: %s\n",
			(unsigned int)target_uid, strerror(errno));
		return false;
	}
set_environment:
	if (pw && pw->pw_name && pw->pw_name[0] != '\0') {
		(void)setenv("USER", pw->pw_name, 1);
		(void)setenv("LOGNAME", pw->pw_name, 1);
	}
	if (pw && pw->pw_dir && pw->pw_dir[0] != '\0') {
		(void)setenv("HOME", pw->pw_dir, 1);
	} else {
		(void)setenv("HOME", "/var/jb/var/mobile", 1);
	}
	return true;
}

static bool resolution_has_interactive_actions(const installondemand_resolution *resolution)
{
	return resolution && (resolution->available_actions &
		(INSTALLONDEMAND_ACTION_INSTALL_NOW |
		 INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER |
		 INSTALLONDEMAND_ACTION_COPY_COMMAND)) != 0;
}

static bool resolution_has_uikit_install_options(const installondemand_resolution *resolution)
{
	return resolution && (resolution->available_actions &
		(INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER |
		 INSTALLONDEMAND_ACTION_COPY_COMMAND)) != 0;
}

static const char *installondemand_auth_kind_string(installondemand_auth_kind kind)
{
	switch (kind) {
		case INSTALLONDEMAND_AUTH_ROOT:
			return "root";
		case INSTALLONDEMAND_AUTH_LOCALAUTH:
			return "localauth";
		default:
			return "none";
	}
}

static installondemand_auth_kind installondemand_auth_kind_from_string(const char *value)
{
	if (!value) {
		return INSTALLONDEMAND_AUTH_NONE;
	}
	if (strcmp(value, "root") == 0) {
		return INSTALLONDEMAND_AUTH_ROOT;
	}
	if (strcmp(value, "localauth") == 0) {
		return INSTALLONDEMAND_AUTH_LOCALAUTH;
	}
	return INSTALLONDEMAND_AUTH_NONE;
}

static bool installondemand_origin_is_root(const installondemand_request *request)
{
	return request && request->origin_uid[0] != '\0' &&
		strtoul(request->origin_uid, NULL, 10) == 0;
}

static void installondemand_restore_effective_user(uid_t saved_euid, gid_t saved_egid)
{
	(void)seteuid(saved_euid);
	(void)setegid(saved_egid);
}

static bool installondemand_run_localauth(const installondemand_request *request)
{
#if ENABLE_PLATFORM_EXTENSIONS
	void *handle;
	InstallOnDemandPAMKeybagUIAuthenticateFn ui_auth;
	const char *reason;
	int caller_pid = 0;
	int rc;

	if (!request) {
		return false;
	}
	handle = dlopen("/var/jb/usr/lib/pam/pam_keybag.2.so", RTLD_NOW | RTLD_LOCAL);
	if (!handle) {
		handle = dlopen("/usr/lib/pam/pam_keybag.2.so", RTLD_NOW | RTLD_LOCAL);
	}
	if (!handle) {
		return false;
	}
	ui_auth = (InstallOnDemandPAMKeybagUIAuthenticateFn)dlsym(handle, "pam_keybag_core_ui_authenticate");
	if (!ui_auth) {
		dlclose(handle);
		return false;
	}
	reason = installondemand_localized_string("prompt.localauth.reason",
		"Authenticate to install command line tools");
	if (request->uikit_pid[0] != '\0') {
		caller_pid = (int)strtol(request->uikit_pid, NULL, 10);
	}
	rc = ui_auth(reason, "Command Line Tools", NULL, caller_pid, 0);
	dlclose(handle);
	return rc == 0;
#else
	(void)request;
	return false;
#endif
}

static bool installondemand_authenticate_for_install(const installondemand_request *request,
	const installondemand_resolution *resolution, int tty_fd)
{
	if (!resolution || resolution->install_auth_kind == INSTALLONDEMAND_AUTH_NONE) {
		return true;
	}
	if (resolution->install_auth_kind == INSTALLONDEMAND_AUTH_ROOT &&
		installondemand_origin_is_root(request)) {
		return true;
	}
	if (resolution->install_auth_kind == INSTALLONDEMAND_AUTH_LOCALAUTH) {
		return installondemand_run_localauth(request);
	}
	(void)tty_fd;
	return false;
}

static int run_install_via_root_auth(const installondemand_request *request,
	const installondemand_resolution *resolution)
{
	const char *apt_path;
	const char *su_path;
	char command[768];

	if (!request || !resolution || resolution->package_name[0] == '\0') {
		return 127;
	}
	if (installondemand_origin_is_root(request)) {
		return run_install_now(resolution->package_name);
	}
	apt_path = installondemand_apt_path();
	su_path = installondemand_su_path();
	if (!apt_path || !su_path) {
		return 127;
	}
	if (!installondemand_become_origin_user(request->origin_uid)) {
		fprintf(stderr, "installondemand: failed to become origin user for root auth\n");
		return 126;
	}
	snprintf(command, sizeof(command), "%s install %s", apt_path, resolution->package_name);
	execl(su_path, su_path, "root", "-c", command, (char *)NULL);
	perror("installondemand: execl su");
	return 126;
}

static void request_export_display_environment(const installondemand_request *request)
{
	if (!request) {
		return;
	}
	if (request->display[0] != '\0') {
		setenv("DISPLAY", request->display, 1);
	}
	if (request->xauthority[0] != '\0') {
		setenv("XAUTHORITY", request->xauthority, 1);
	}
	if (request->wayland_display[0] != '\0') {
		setenv("WAYLAND_DISPLAY", request->wayland_display, 1);
	}
	if (request->xdg_runtime_dir[0] != '\0') {
		setenv("XDG_RUNTIME_DIR", request->xdg_runtime_dir, 1);
	}
	if (request->xdg_session_type[0] != '\0') {
		setenv("XDG_SESSION_TYPE", request->xdg_session_type, 1);
	}
	if (request->origin_cwd[0] != '\0') {
		(void)chdir(request->origin_cwd);
	}
}

static CFStringRef installondemand_lookup_cfstring(const char *symbol)
{
	CFStringRef *ptr = (CFStringRef *)installondemand_lookup_symbol(symbol);
	return ptr ? *ptr : NULL;
}

static installondemand_prompt_action run_uikit_resolution_prompt(const installondemand_resolution *resolution,
	const char *title_override, const char *subtitle_override)
{
	CFMutableDictionaryRef alert;
	CFStringRef header_key;
	CFStringRef message_key;
	CFStringRef default_button_key;
	CFStringRef alternate_button_key;
	CFStringRef other_button_key;
	CFStringRef cf_title = NULL;
	CFStringRef cf_subtitle = NULL;
	CFStringRef cf_default = NULL;
	CFStringRef cf_alternate = NULL;
	CFStringRef cf_other = NULL;
	CFOptionFlags response = INSTALLONDEMAND_CFUSER_CANCEL_RESPONSE;
	InstallOnDemandCFUserNotificationRef notification;
	InstallOnDemandCFUserNotificationCreateFn CFUserNotificationCreateFn;
	InstallOnDemandCFUserNotificationReceiveResponseFn CFUserNotificationReceiveResponseFn;
	installondemand_prompt_action default_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	installondemand_prompt_action alternate_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	installondemand_prompt_action other_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	SInt32 status;
	const char *title;
	const char *subtitle;

	title = title_override ? title_override : (resolution ? resolution->title : "installondemand");
	subtitle = subtitle_override ? subtitle_override : (resolution ? resolution->subtitle : "");

	alert = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (!alert) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	CFUserNotificationCreateFn = (InstallOnDemandCFUserNotificationCreateFn)installondemand_lookup_symbol("CFUserNotificationCreate");
	CFUserNotificationReceiveResponseFn = (InstallOnDemandCFUserNotificationReceiveResponseFn)installondemand_lookup_symbol("CFUserNotificationReceiveResponse");
	header_key = installondemand_lookup_cfstring("kCFUserNotificationAlertHeaderKey");
	message_key = installondemand_lookup_cfstring("kCFUserNotificationAlertMessageKey");
	default_button_key = installondemand_lookup_cfstring("kCFUserNotificationDefaultButtonTitleKey");
	alternate_button_key = installondemand_lookup_cfstring("kCFUserNotificationAlternateButtonTitleKey");
	other_button_key = installondemand_lookup_cfstring("kCFUserNotificationOtherButtonTitleKey");
	if (!CFUserNotificationCreateFn || !CFUserNotificationReceiveResponseFn ||
		!header_key || !message_key || !default_button_key || !alternate_button_key || !other_button_key) {
		CFRelease(alert);
		fprintf(stderr, "installondemand: CFUserNotification symbols unavailable\n");
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}

	cf_title = CFStringCreateWithCString(kCFAllocatorDefault, title, kCFStringEncodingUTF8);
	cf_subtitle = CFStringCreateWithCString(kCFAllocatorDefault, subtitle, kCFStringEncodingUTF8);
	if (!cf_title || !cf_subtitle) {
		if (cf_title) CFRelease(cf_title);
		if (cf_subtitle) CFRelease(cf_subtitle);
		CFRelease(alert);
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}

	if (resolution && (resolution->available_actions & INSTALLONDEMAND_ACTION_INSTALL_NOW) != 0) {
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER) != 0) {
			default_action = INSTALLONDEMAND_PROMPT_ACTION_OPEN_PACKAGE_MANAGER;
			cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.open_package_manager", "Open in Package Manager"), kCFStringEncodingUTF8);
		} else if ((resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0) {
			default_action = INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND;
			cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.copy_command", "Copy Command"), kCFStringEncodingUTF8);
		} else {
			default_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
			cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
		}
		alternate_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER) != 0 ||
			(resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0) {
			other_action = INSTALLONDEMAND_PROMPT_ACTION_MORE_OPTIONS;
			cf_other = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.more_options", "More Options"), kCFStringEncodingUTF8);
			cf_alternate = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
			alternate_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
			if (cf_alternate && cf_other) {
				CFStringRef tmp_button = cf_alternate;
				installondemand_prompt_action tmp_action = alternate_action;
				cf_alternate = cf_other;
				alternate_action = other_action;
				cf_other = tmp_button;
				other_action = tmp_action;
			}
		} else {
			cf_alternate = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
		}
	} else if (resolution && (resolution->available_actions & INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER) != 0) {
		default_action = INSTALLONDEMAND_PROMPT_ACTION_OPEN_PACKAGE_MANAGER;
		cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.open_package_manager", "Open in Package Manager"), kCFStringEncodingUTF8);
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0) {
			alternate_action = INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND;
			cf_alternate = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.copy_command", "Copy Command"), kCFStringEncodingUTF8);
		}
		other_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
		cf_other = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
	} else if (resolution && (resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0) {
		default_action = INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND;
		cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.copy_command", "Copy Command"), kCFStringEncodingUTF8);
		other_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
		cf_other = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
	} else {
		default_action = INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
		cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
	}
	if (!cf_default || (alternate_action != INSTALLONDEMAND_PROMPT_ACTION_CANCEL && !cf_alternate) ||
		(other_action != INSTALLONDEMAND_PROMPT_ACTION_CANCEL && !cf_other)) {
		if (cf_title) CFRelease(cf_title);
		if (cf_subtitle) CFRelease(cf_subtitle);
		if (cf_default) CFRelease(cf_default);
		if (cf_alternate) CFRelease(cf_alternate);
		if (cf_other) CFRelease(cf_other);
		CFRelease(alert);
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}

	CFDictionarySetValue(alert, header_key, cf_title);
	CFDictionarySetValue(alert, message_key, cf_subtitle);
	CFDictionarySetValue(alert, default_button_key, cf_default);
	if (cf_alternate) {
		CFDictionarySetValue(alert, alternate_button_key, cf_alternate);
	}
	if (cf_other) {
		CFDictionarySetValue(alert, other_button_key, cf_other);
	}

	notification = CFUserNotificationCreateFn(kCFAllocatorDefault, 0,
		INSTALLONDEMAND_CFUSER_NOTE_ALERT_LEVEL, NULL, alert);
	CFRelease(cf_title);
	CFRelease(cf_subtitle);
	CFRelease(cf_default);
	if (cf_alternate) CFRelease(cf_alternate);
	if (cf_other) CFRelease(cf_other);
	CFRelease(alert);
	if (!notification) {
		fprintf(stderr, "installondemand: CFUserNotificationCreate returned null\n");
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}

	status = CFUserNotificationReceiveResponseFn(notification, 120.0, &response);
	fprintf(stderr, "installondemand: cfusernotification status=%d response=%lu\n",
		(int)status, (unsigned long)response);
	CFRelease((CFTypeRef)notification);
	if (status != 0) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	switch (response) {
		case 0:
			return default_action;
		case 1:
			return alternate_action;
		case 2:
			return other_action;
		default:
			return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
}

static installondemand_prompt_action run_uikit_more_options_prompt(const installondemand_resolution *resolution)
{
	CFMutableDictionaryRef alert;
	CFStringRef header_key;
	CFStringRef message_key;
	CFStringRef default_button_key;
	CFStringRef alternate_button_key;
	CFStringRef other_button_key;
	CFStringRef cf_title = NULL;
	CFStringRef cf_subtitle = NULL;
	CFStringRef cf_default = NULL;
	CFStringRef cf_alternate = NULL;
	CFStringRef cf_other = NULL;
	CFOptionFlags response = INSTALLONDEMAND_CFUSER_CANCEL_RESPONSE;
	InstallOnDemandCFUserNotificationRef notification;
	InstallOnDemandCFUserNotificationCreateFn CFUserNotificationCreateFn;
	InstallOnDemandCFUserNotificationReceiveResponseFn CFUserNotificationReceiveResponseFn;
	SInt32 status;
	char title_buf[512];
	char subtitle_buf[1024];

	if (!resolution) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	alert = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (!alert) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	CFUserNotificationCreateFn = (InstallOnDemandCFUserNotificationCreateFn)installondemand_lookup_symbol("CFUserNotificationCreate");
	CFUserNotificationReceiveResponseFn = (InstallOnDemandCFUserNotificationReceiveResponseFn)installondemand_lookup_symbol("CFUserNotificationReceiveResponse");
	header_key = installondemand_lookup_cfstring("kCFUserNotificationAlertHeaderKey");
	message_key = installondemand_lookup_cfstring("kCFUserNotificationAlertMessageKey");
	default_button_key = installondemand_lookup_cfstring("kCFUserNotificationDefaultButtonTitleKey");
	alternate_button_key = installondemand_lookup_cfstring("kCFUserNotificationAlternateButtonTitleKey");
	other_button_key = installondemand_lookup_cfstring("kCFUserNotificationOtherButtonTitleKey");
	if (!CFUserNotificationCreateFn || !CFUserNotificationReceiveResponseFn ||
		!header_key || !message_key || !default_button_key || !alternate_button_key || !other_button_key) {
		CFRelease(alert);
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	snprintf(title_buf, sizeof(title_buf),
		installondemand_localized_string("prompt.title",
			"The \"%s\" command requires the \"%s\" package. Would you like to install now?"),
		resolution->tool_name[0] != '\0' ? resolution->tool_name : "tool",
		resolution->package_name[0] != '\0' ? resolution->package_name : "command line tools");
	snprintf(subtitle_buf, sizeof(subtitle_buf),
		installondemand_localized_string("prompt.subtitle",
			"By installing, command will be run:\n%s"),
		resolution->install_command[0] != '\0' ? resolution->install_command : "");
	cf_title = CFStringCreateWithCString(kCFAllocatorDefault,
		title_buf,
		kCFStringEncodingUTF8);
	cf_subtitle = CFStringCreateWithCString(kCFAllocatorDefault,
		subtitle_buf,
		kCFStringEncodingUTF8);
	cf_default = CFStringCreateWithCString(kCFAllocatorDefault,
		installondemand_localized_string("button.install_now", "Install Now"), kCFStringEncodingUTF8);
	cf_alternate = CFStringCreateWithCString(kCFAllocatorDefault,
		installondemand_localized_string("button.copy_command", "Copy Command"), kCFStringEncodingUTF8);
	cf_other = CFStringCreateWithCString(kCFAllocatorDefault,
		installondemand_localized_string("button.go_back", "Go Back"), kCFStringEncodingUTF8);
	if (!cf_title || !cf_subtitle || !cf_default || !cf_alternate || !cf_other) {
		if (cf_title) CFRelease(cf_title);
		if (cf_subtitle) CFRelease(cf_subtitle);
		if (cf_default) CFRelease(cf_default);
		if (cf_alternate) CFRelease(cf_alternate);
		if (cf_other) CFRelease(cf_other);
		CFRelease(alert);
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	CFDictionarySetValue(alert, header_key, cf_title);
	CFDictionarySetValue(alert, message_key, cf_subtitle);
	CFDictionarySetValue(alert, default_button_key, cf_default);
	CFDictionarySetValue(alert, alternate_button_key, cf_alternate);
	CFDictionarySetValue(alert, other_button_key, cf_other);
	notification = CFUserNotificationCreateFn(kCFAllocatorDefault, 0,
		INSTALLONDEMAND_CFUSER_NOTE_ALERT_LEVEL, NULL, alert);
	CFRelease(cf_title);
	CFRelease(cf_subtitle);
	CFRelease(cf_default);
	CFRelease(cf_alternate);
	CFRelease(cf_other);
	CFRelease(alert);
	if (!notification) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	status = CFUserNotificationReceiveResponseFn(notification, 120.0, &response);
	CFRelease((CFTypeRef)notification);
	if (status != 0) {
		return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
	switch (response) {
		case 0:
			return INSTALLONDEMAND_PROMPT_ACTION_INSTALL_NOW;
		case 1:
			return INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND;
		case 2:
			return INSTALLONDEMAND_PROMPT_ACTION_GO_BACK;
		default:
			return INSTALLONDEMAND_PROMPT_ACTION_CANCEL;
	}
}

static int run_uikit_prompt_child(const char *title, const char *subtitle, const char *package_name,
	const char *package_manager_url, const char *install_command, const char *tool_name,
	unsigned int available_actions, const char *origin_uid,
	const char *origin_kind, const char *origin_pid, const char *uikit_pid,
	const char *auth_kind_string)
{
	installondemand_resolution resolution;
	installondemand_request request;
	installondemand_prompt_action action;
	uid_t saved_euid = 0;
	gid_t saved_egid = 0;
	bool switched_user = false;

	memset(&request, 0, sizeof(request));
	memset(&resolution, 0, sizeof(resolution));
	if (title) {
		strlcpy(resolution.title, title, sizeof(resolution.title));
	}
	if (subtitle) {
		strlcpy(resolution.subtitle, subtitle, sizeof(resolution.subtitle));
	}
	if (package_name) {
		strlcpy(resolution.package_name, package_name, sizeof(resolution.package_name));
	}
	if (package_manager_url) {
		strlcpy(resolution.package_manager_url, package_manager_url, sizeof(resolution.package_manager_url));
	}
	if (install_command) {
		strlcpy(resolution.install_command, install_command, sizeof(resolution.install_command));
	}
	if (tool_name) {
		strlcpy(resolution.tool_name, tool_name, sizeof(resolution.tool_name));
	}
	if (origin_uid) {
		strlcpy(request.origin_uid, origin_uid, sizeof(request.origin_uid));
	}
	if (origin_kind) {
		strlcpy(request.origin_kind, origin_kind, sizeof(request.origin_kind));
	}
	if (origin_pid) {
		strlcpy(request.origin_pid, origin_pid, sizeof(request.origin_pid));
	}
	if (uikit_pid) {
		strlcpy(request.uikit_pid, uikit_pid, sizeof(request.uikit_pid));
	}
	resolution.available_actions = available_actions | INSTALLONDEMAND_ACTION_CANCEL;
	resolution.install_auth_kind = installondemand_auth_kind_from_string(auth_kind_string);
	switched_user = installondemand_switch_effective_user(origin_uid, &saved_euid, &saved_egid);
	if (!switched_user) {
		fprintf(stderr, "installondemand: failed to switch UI user context\n");
	}
	action = run_uikit_resolution_prompt(&resolution, resolution.title, resolution.subtitle);
	if (action == INSTALLONDEMAND_PROMPT_ACTION_MORE_OPTIONS) {
		action = run_uikit_more_options_prompt(&resolution);
	}
	fprintf(stderr, "installondemand: uikit prompt action=%d\n", (int)action);
	switch (action) {
		case INSTALLONDEMAND_PROMPT_ACTION_INSTALL_NOW:
			if (switched_user) {
				installondemand_restore_effective_user(saved_euid, saved_egid);
				switched_user = false;
			}
			if (!installondemand_authenticate_for_install(&request, &resolution, -1)) {
				fprintf(stderr, "installondemand: UIKit install authentication failed\n");
				return 1;
			}
			return run_install_now(resolution.package_name);
		case INSTALLONDEMAND_PROMPT_ACTION_OPEN_PACKAGE_MANAGER:
		{
			int rc = run_open_package_manager(resolution.package_manager_url);
			if (switched_user) {
				installondemand_restore_effective_user(saved_euid, saved_egid);
			}
			return rc;
		}
		case INSTALLONDEMAND_PROMPT_ACTION_COPY_COMMAND:
		{
			int rc = run_copy_command(&request, &resolution);
			if (switched_user) {
				installondemand_restore_effective_user(saved_euid, saved_egid);
			}
			return rc;
		}
		default:
			if (switched_user) {
				installondemand_restore_effective_user(saved_euid, saved_egid);
			}
			return 0;
	}
}

static int run_test_uikit_alert(const char *title, const char *subtitle)
{
	installondemand_resolution resolution;

	memset(&resolution, 0, sizeof(resolution));
	resolution.available_actions = INSTALLONDEMAND_ACTION_CANCEL |
		INSTALLONDEMAND_ACTION_INSTALL_NOW |
		INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER;
	return run_uikit_resolution_prompt(&resolution, title, subtitle) ==
		INSTALLONDEMAND_PROMPT_ACTION_CANCEL ? 0 : 0;
}

static int run_install_now(const char *package_name)
{
	const char *apt_path = installondemand_apt_path();

	if (!package_name || package_name[0] == '\0' || !apt_path) {
		return 127;
	}
	execl(apt_path, apt_path, "install", package_name, (char *)NULL);
	perror("installondemand: execl apt");
	return 126;
}

static int run_open_package_manager(const char *url)
{
	if (!url || url[0] == '\0') {
		return 127;
	}
	return installondemand_open_url(url);
}

static int run_copy_command(const installondemand_request *request, const installondemand_resolution *resolution)
{
	char helper[MAXPATHLEN];
	char *pbcopy_argv[] = { helper, NULL };
	char *wl_copy_argv[] = { helper, NULL };
	char *xclip_argv[] = { helper, "-selection", "clipboard", NULL };

	if (!resolution || resolution->install_command[0] == '\0') {
		return 127;
	}
	if (request) {
		request_export_display_environment(request);
	}
	if (installondemand_copy_to_system_pasteboard(resolution->install_command)) {
		return 0;
	}
	if (find_executable_in_path("pbcopy", helper, sizeof(helper)) &&
		run_stdin_program(pbcopy_argv, resolution->install_command) == 0) {
		return 0;
	}
	if (request && request->wayland_display[0] != '\0' &&
		find_executable_in_path("wl-copy", helper, sizeof(helper)) &&
		run_stdin_program(wl_copy_argv, resolution->install_command) == 0) {
		return 0;
	}
	if (request && request->display[0] != '\0' &&
		find_executable_in_path("xclip", helper, sizeof(helper)) &&
		run_stdin_program(xclip_argv, resolution->install_command) == 0) {
		return 0;
	}
	return 127;
}

static void tty_show_and_maybe_act(const installondemand_request *request, const installondemand_resolution *resolution)
{
	int fd;
	struct pollfd pfd;
	char answer[32];
	ssize_t answer_len;
	const char *prompt = "Choice [c]";
	bool has_install;
	bool has_open_pm;
	bool has_copy;

	if (!request || !resolution || request->tty_path[0] == '\0') {
		return;
	}
	if (resolution_has_interactive_actions(resolution) &&
		strcmp(request->origin_kind, "ssh") != 0 &&
		strcmp(request->origin_kind, "tty") != 0) {
		return;
	}
	fd = open(request->tty_path, O_RDWR | O_NOCTTY);
	if (fd < 0) {
		return;
	}
	dprintf(fd, "%s\n%s\n", resolution->title, resolution->subtitle);
	has_install = (resolution->available_actions & INSTALLONDEMAND_ACTION_INSTALL_NOW) != 0;
	has_open_pm = (resolution->available_actions & INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER) != 0;
	has_copy = (resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0;
	if (has_install && has_open_pm && has_copy) {
		prompt = "Choice [c/i/o/p]";
	} else if (has_install && has_open_pm) {
		prompt = "Choice [c/i/o]";
	} else if (has_install && has_copy) {
		prompt = "Choice [c/i/p]";
	} else if (has_open_pm && has_copy) {
		prompt = "Choice [c/o/p]";
	} else if (has_install) {
		prompt = "Choice [c/i]";
	} else if (has_open_pm) {
		prompt = "Choice [c/o]";
	} else if (has_copy) {
		prompt = "Choice [c/p]";
	}
	if (!has_install && !has_open_pm && !has_copy) {
		close(fd);
		return;
	}
	if (has_install) {
		dprintf(fd, "  i) %s\n", installondemand_localized_string("button.install_now", "Install Now"));
	}
	if (has_open_pm) {
		dprintf(fd, "  o) %s\n", installondemand_localized_string("button.open_package_manager", "Open in Package Manager"));
	}
	if (has_copy) {
		dprintf(fd, "  p) %s\n", installondemand_localized_string("button.copy_command", "Copy Command"));
	}
	dprintf(fd, "  c) %s\n", installondemand_localized_string("button.cancel", "Cancel"));
	dprintf(fd, "%s: ", prompt);
	memset(&pfd, 0, sizeof(pfd));
	pfd.fd = fd;
	pfd.events = POLLIN;
	if (poll(&pfd, 1, 30000) > 0 && (pfd.revents & POLLIN) != 0) {
		answer_len = read(fd, answer, sizeof(answer) - 1);
		if (answer_len > 0) {
			answer[answer_len] = '\0';
			switch (answer[0]) {
				case 'i':
				case 'I':
					if (has_install) {
						dprintf(fd, "Running: %s\n", resolution->install_command);
						dup2(fd, STDIN_FILENO);
						dup2(fd, STDOUT_FILENO);
						dup2(fd, STDERR_FILENO);
						close(fd);
						_exit(run_install_via_root_auth(request, resolution));
					}
					break;
				case 'o':
				case 'O':
					if (has_open_pm) {
						dprintf(fd, "Opening: %s\n", resolution->package_manager_url);
						dup2(fd, STDIN_FILENO);
						dup2(fd, STDOUT_FILENO);
						dup2(fd, STDERR_FILENO);
						close(fd);
						_exit(run_open_package_manager(resolution->package_manager_url));
					}
					break;
				case 'p':
				case 'P':
					if (has_copy) {
						int copy_rc = run_copy_command(request, resolution);
						if (copy_rc == 0) {
							dprintf(fd, "Copied: %s\n", resolution->install_command);
						} else {
							dprintf(fd, "Clipboard helper unavailable. Command: %s\n", resolution->install_command);
						}
					}
					break;
				default:
					dprintf(fd, "Cancelled.\n");
					break;
			}
		}
	}
	close(fd);
}

static void dispatch_tty_frontend(const installondemand_request *request, const installondemand_resolution *resolution)
{
	pid_t pid;

	if (!request || !resolution || request->tty_path[0] == '\0') {
		return;
	}
	if (strcmp(request->origin_kind, "ssh") != 0 && strcmp(request->origin_kind, "tty") != 0) {
		if (!resolution_has_interactive_actions(resolution)) {
			goto spawn_notice;
		}
		return;
	}
spawn_notice:
	pid = fork();
	if (pid == 0) {
		tty_show_and_maybe_act(request, resolution);
		_exit(0);
	}
}

static void dispatch_uikit_frontend(const installondemand_request *request, const installondemand_resolution *resolution)
{
	pid_t pid;
	posix_spawn_file_actions_t actions;
	char available_actions_buf[16];
	char origin_uid_buf[32];
	char origin_kind_buf[16];
	char origin_pid_buf[32];
	char uikit_pid_buf[32];
	char auth_kind_buf[16];
	char *const argv[] = {
		(char *)installondemand_executable_path(),
		(char *)"--uikit-prompt",
		(char *)resolution->title,
		(char *)resolution->subtitle,
		(char *)resolution->package_name,
		(char *)resolution->package_manager_url,
		(char *)resolution->install_command,
		(char *)resolution->tool_name,
		available_actions_buf,
		origin_uid_buf,
		origin_kind_buf,
		origin_pid_buf,
		uikit_pid_buf,
		auth_kind_buf,
		NULL
	};
	int rc;

	if (!request || !resolution) {
		return;
	}
	if (strcmp(request->origin_kind, "uikit") != 0) {
		return;
	}
	if ((resolution->available_actions &
		(INSTALLONDEMAND_ACTION_INSTALL_NOW | INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER | INSTALLONDEMAND_ACTION_COPY_COMMAND)) == 0) {
		return;
	}
	snprintf(available_actions_buf, sizeof(available_actions_buf), "%u",
		resolution->available_actions &
		(INSTALLONDEMAND_ACTION_INSTALL_NOW | INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER | INSTALLONDEMAND_ACTION_COPY_COMMAND));
	snprintf(origin_uid_buf, sizeof(origin_uid_buf), "%s",
		request->origin_uid[0] != '\0' ? request->origin_uid : "501");
	snprintf(origin_kind_buf, sizeof(origin_kind_buf), "%s",
		request->origin_kind[0] != '\0' ? request->origin_kind : "uikit");
	snprintf(origin_pid_buf, sizeof(origin_pid_buf), "%s",
		request->origin_pid[0] != '\0' ? request->origin_pid : "0");
	snprintf(uikit_pid_buf, sizeof(uikit_pid_buf), "%s",
		request->uikit_pid[0] != '\0' ? request->uikit_pid : request->origin_pid);
	snprintf(auth_kind_buf, sizeof(auth_kind_buf), "%s",
		installondemand_auth_kind_string(resolution->install_auth_kind));
	posix_spawn_file_actions_init(&actions);
	rc = posix_spawn(&pid, installondemand_executable_path(), &actions, NULL, argv, environ);
	posix_spawn_file_actions_destroy(&actions);
	if (rc != 0) {
		return;
	}
}

static void terminal_set_resolution_environment(const installondemand_request *request,
	const installondemand_resolution *resolution)
{
	char actions_buf[16];
	const char *apt_path;
	const char *uiopen_path;

	if (!request || !resolution) {
		return;
	}
	snprintf(actions_buf, sizeof(actions_buf), "%u", resolution->available_actions);
	setenv("INSTALLONDEMAND_PROMPT_TITLE", resolution->title, 1);
	setenv("INSTALLONDEMAND_PROMPT_SUBTITLE", resolution->subtitle, 1);
	setenv("INSTALLONDEMAND_PACKAGE_NAME", resolution->package_name, 1);
	setenv("INSTALLONDEMAND_INSTALL_COMMAND", resolution->install_command, 1);
	setenv("INSTALLONDEMAND_PACKAGE_MANAGER_URL", resolution->package_manager_url, 1);
	setenv("INSTALLONDEMAND_AUTH_KIND", installondemand_auth_kind_string(resolution->install_auth_kind), 1);
	if (resolution->direct_install_enabled) {
		setenv("INSTALLONDEMAND_DIRECT_INSTALL_ENABLED", "1", 1);
	} else {
		unsetenv("INSTALLONDEMAND_DIRECT_INSTALL_ENABLED");
	}
	if (request->origin_uid[0] != '\0') {
		setenv("INSTALLONDEMAND_ORIGIN_UID", request->origin_uid, 1);
	}
	setenv("INSTALLONDEMAND_EXEC_PATH", installondemand_executable_path(), 1);
	setenv("INSTALLONDEMAND_ACTIONS", actions_buf, 1);
	setenv("INSTALLONDEMAND_BUTTON_CANCEL", installondemand_localized_string("button.cancel", "Cancel"), 1);
	setenv("INSTALLONDEMAND_BUTTON_INSTALL_NOW", installondemand_localized_string("button.install_now", "Install Now"), 1);
	setenv("INSTALLONDEMAND_BUTTON_OPEN_PM", installondemand_localized_string("button.open_package_manager", "Open in Package Manager"), 1);
	setenv("INSTALLONDEMAND_BUTTON_COPY_COMMAND", installondemand_localized_string("button.copy_command", "Copy Command"), 1);
	apt_path = installondemand_apt_path();
	if (apt_path) {
		setenv("INSTALLONDEMAND_APT_PATH", apt_path, 1);
	}
	uiopen_path = installondemand_uiopen_path();
	if (uiopen_path) {
		setenv("INSTALLONDEMAND_UIOPEN_PATH", uiopen_path, 1);
	}
}

static bool find_terminal_for_request(const installondemand_request *request, char *terminal, size_t terminal_size)
{
	const char *override;
	static const char *const wayland_terminals[] = {
		"foot", "kitty", "alacritty", "wezterm", "x-terminal-emulator", "xterm", "uxterm", NULL
	};
	static const char *const x11_terminals[] = {
		"x-terminal-emulator", "xterm", "uxterm", "kitty", "alacritty", "wezterm", "xfce4-terminal", "lxterminal", "konsole", "gnome-terminal", NULL
	};

	override = getenv("INSTALLONDEMAND_TERMINAL");
	if (!override || override[0] == '\0') {
		if (request && strcmp(request->origin_kind, "wayland") == 0) {
			override = getenv("INSTALLONDEMAND_WAYLAND_TERMINAL");
		} else {
			override = getenv("INSTALLONDEMAND_X11_TERMINAL");
		}
	}
	if (override && override[0] != '\0') {
		return find_executable_in_path(override, terminal, terminal_size);
	}
	if (request && strcmp(request->origin_kind, "wayland") == 0) {
		return find_first_executable(wayland_terminals, terminal, terminal_size);
	}
	return find_first_executable(x11_terminals, terminal, terminal_size);
}

static const char *terminal_basename(const char *path)
{
	const char *slash;

	if (!path) {
		return "";
	}
	slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

static void run_display_terminal_prompt_child(const installondemand_request *request,
	const installondemand_resolution *resolution)
{
	char terminal[MAXPATHLEN];
	const char *shell = installondemand_shell_path();
	const char *name;
	static const char *script =
		"printf '%s\\n%s\\n\\n' \"$INSTALLONDEMAND_PROMPT_TITLE\" \"$INSTALLONDEMAND_PROMPT_SUBTITLE\"\n"
		"actions=${INSTALLONDEMAND_ACTIONS:-1}\n"
		"if [ $((actions & 14)) -eq 0 ]; then printf '\\nPress Return to close. '; IFS= read -r _; exit 0; fi\n"
		"choices=c\n"
		"if [ $((actions & 2)) -ne 0 ]; then printf '  i) %s\\n' \"$INSTALLONDEMAND_BUTTON_INSTALL_NOW\"; choices=${choices}/i; fi\n"
		"if [ $((actions & 4)) -ne 0 ]; then printf '  o) %s\\n' \"$INSTALLONDEMAND_BUTTON_OPEN_PM\"; choices=${choices}/o; fi\n"
		"if [ $((actions & 8)) -ne 0 ]; then printf '  p) %s\\n' \"$INSTALLONDEMAND_BUTTON_COPY_COMMAND\"; choices=${choices}/p; fi\n"
		"printf '  c) %s\\nChoice [%s]: ' \"$INSTALLONDEMAND_BUTTON_CANCEL\" \"$choices\"\n"
		"IFS= read -r answer || answer=c\n"
		"case \"$answer\" in\n"
		"  i|I) if [ $((actions & 2)) -ne 0 ] && [ -n \"$INSTALLONDEMAND_APT_PATH\" ]; then printf 'Running: %s\\n' \"$INSTALLONDEMAND_INSTALL_COMMAND\"; if [ \"${INSTALLONDEMAND_AUTH_KIND:-none}\" = root ] && [ \"${INSTALLONDEMAND_ORIGIN_UID:-1}\" != 0 ]; then /usr/bin/su root -c \"$INSTALLONDEMAND_INSTALL_COMMAND\"; rc=$?; else \"$INSTALLONDEMAND_APT_PATH\" install \"$INSTALLONDEMAND_PACKAGE_NAME\"; rc=$?; fi; printf '\\napt exited %s\\n' \"$rc\"; else printf 'Install action unavailable.\\n'; fi ;;\n"
		"  o|O) if [ $((actions & 4)) -ne 0 ] && [ -n \"$INSTALLONDEMAND_EXEC_PATH\" ]; then printf 'Opening: %s\\n' \"$INSTALLONDEMAND_PACKAGE_MANAGER_URL\"; \"$INSTALLONDEMAND_EXEC_PATH\" --open-package-manager \"$INSTALLONDEMAND_PACKAGE_MANAGER_URL\"; elif [ $((actions & 4)) -ne 0 ] && [ -n \"$INSTALLONDEMAND_UIOPEN_PATH\" ]; then printf 'Opening: %s\\n' \"$INSTALLONDEMAND_PACKAGE_MANAGER_URL\"; \"$INSTALLONDEMAND_UIOPEN_PATH\" \"$INSTALLONDEMAND_PACKAGE_MANAGER_URL\"; else printf 'Package manager action unavailable.\\n'; fi ;;\n"
		"  p|P) if [ $((actions & 8)) -ne 0 ]; then copied=0; if command -v pbcopy >/dev/null 2>&1 && printf '%s' \"$INSTALLONDEMAND_INSTALL_COMMAND\" | pbcopy; then copied=1; elif [ -n \"$WAYLAND_DISPLAY\" ] && command -v wl-copy >/dev/null 2>&1 && printf '%s' \"$INSTALLONDEMAND_INSTALL_COMMAND\" | wl-copy; then copied=1; elif [ -n \"$DISPLAY\" ] && command -v xclip >/dev/null 2>&1 && printf '%s' \"$INSTALLONDEMAND_INSTALL_COMMAND\" | xclip -selection clipboard; then copied=1; fi; if [ \"$copied\" = 1 ]; then printf 'Copied: %s\\n' \"$INSTALLONDEMAND_INSTALL_COMMAND\"; else printf 'Clipboard helper unavailable. Command: %s\\n' \"$INSTALLONDEMAND_INSTALL_COMMAND\"; fi; fi ;;\n"
		"  *) printf 'Cancelled.\\n' ;;\n"
		"esac\n"
		"printf '\\nPress Return to close. '; IFS= read -r _\n";

	if (!request || !resolution || !find_terminal_for_request(request, terminal, sizeof(terminal))) {
		_exit(127);
	}
	if (!installondemand_become_origin_user(request->origin_uid) &&
		request->origin_uid[0] != '\0' && strtoul(request->origin_uid, NULL, 10) != 0) {
		_exit(126);
	}
	request_export_display_environment(request);
	terminal_set_resolution_environment(request, resolution);
	name = terminal_basename(terminal);
	if (strcmp(name, "gnome-terminal") == 0) {
		char *const argv[] = { terminal, "--", (char *)shell, "-lc", (char *)script, NULL };
		execv(terminal, argv);
	} else if (strcmp(name, "konsole") == 0) {
		char *const argv[] = { terminal, "-e", (char *)shell, "-lc", (char *)script, NULL };
		execv(terminal, argv);
	} else {
		char *const argv[] = { terminal, "-T", "Install Command Line Tools", "-e", (char *)shell, "-lc", (char *)script, NULL };
		execv(terminal, argv);
	}
	_exit(126);
}

static void dispatch_display_frontend(const installondemand_request *request, const installondemand_resolution *resolution)
{
	pid_t pid;

	if (!request || !resolution) {
		return;
	}
	if (strcmp(request->origin_kind, "x11") != 0 && strcmp(request->origin_kind, "wayland") != 0) {
		return;
	}
	if ((resolution->available_actions &
		(INSTALLONDEMAND_ACTION_INSTALL_NOW | INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER | INSTALLONDEMAND_ACTION_COPY_COMMAND)) == 0) {
		return;
	}
	pid = fork();
	if (pid == 0) {
		run_display_terminal_prompt_child(request, resolution);
	}
}

static CFDataRef make_reply(const installondemand_request *request, const installondemand_resolution *resolution, const char *status)
{
	CFMutableDictionaryRef reply;
	CFDataRef reply_data;
	CFStringRef cf_status;
	CFStringRef cf_origin;
	CFStringRef cf_uikit_pid;
	CFStringRef cf_package;
	CFStringRef cf_command;
	CFStringRef cf_title;
	CFStringRef cf_subtitle;
	CFStringRef cf_pm_url;
	CFStringRef cf_cancel;
	CFStringRef cf_install_now;
	CFStringRef cf_open_pm;
	CFStringRef cf_copy_command;

	reply = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
		&kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (!reply) {
		return NULL;
	}

	cf_status = CFStringCreateWithCString(kCFAllocatorDefault, status, kCFStringEncodingUTF8);
	if (cf_status) {
		CFDictionarySetValue(reply, CFSTR("status"), cf_status);
		CFRelease(cf_status);
	}
	if (request && request->tool_name[0] != '\0') {
		CFStringRef cf_tool = CFStringCreateWithCString(kCFAllocatorDefault, request->tool_name, kCFStringEncodingUTF8);
		if (cf_tool) {
			CFDictionarySetValue(reply, CFSTR("tool-name"), cf_tool);
			CFRelease(cf_tool);
		}
	}
	if (request && request->origin_kind[0] != '\0') {
		cf_origin = CFStringCreateWithCString(kCFAllocatorDefault, request->origin_kind, kCFStringEncodingUTF8);
		if (cf_origin) {
			CFDictionarySetValue(reply, CFSTR("resolved-origin-kind"), cf_origin);
			CFRelease(cf_origin);
		}
	}
	if (request && request->uikit_pid[0] != '\0') {
		cf_uikit_pid = CFStringCreateWithCString(kCFAllocatorDefault, request->uikit_pid, kCFStringEncodingUTF8);
		if (cf_uikit_pid) {
			CFDictionarySetValue(reply, CFSTR("resolved-uikit-pid"), cf_uikit_pid);
			CFRelease(cf_uikit_pid);
		}
	}
	if (resolution) {
		CFNumberRef cf_actions;

		if (resolution->status[0] != '\0') {
			CFStringRef cf_resolution_status = CFStringCreateWithCString(kCFAllocatorDefault, resolution->status, kCFStringEncodingUTF8);
			if (cf_resolution_status) {
				CFDictionarySetValue(reply, CFSTR("resolution-status"), cf_resolution_status);
				CFRelease(cf_resolution_status);
			}
		}
		if (resolution->package_name[0] != '\0') {
			cf_package = CFStringCreateWithCString(kCFAllocatorDefault, resolution->package_name, kCFStringEncodingUTF8);
			if (cf_package) {
				CFDictionarySetValue(reply, CFSTR("package-name"), cf_package);
				CFRelease(cf_package);
			}
		}
		if (resolution->install_command[0] != '\0') {
			cf_command = CFStringCreateWithCString(kCFAllocatorDefault, resolution->install_command, kCFStringEncodingUTF8);
			if (cf_command) {
				CFDictionarySetValue(reply, CFSTR("install-command"), cf_command);
				CFRelease(cf_command);
			}
		}
		if (resolution->title[0] != '\0') {
			cf_title = CFStringCreateWithCString(kCFAllocatorDefault, resolution->title, kCFStringEncodingUTF8);
			if (cf_title) {
				CFDictionarySetValue(reply, CFSTR("title"), cf_title);
				CFRelease(cf_title);
			}
		}
		if (resolution->subtitle[0] != '\0') {
			cf_subtitle = CFStringCreateWithCString(kCFAllocatorDefault, resolution->subtitle, kCFStringEncodingUTF8);
			if (cf_subtitle) {
				CFDictionarySetValue(reply, CFSTR("subtitle"), cf_subtitle);
				CFRelease(cf_subtitle);
			}
		}
		if (resolution->package_manager_url[0] != '\0') {
			cf_pm_url = CFStringCreateWithCString(kCFAllocatorDefault, resolution->package_manager_url, kCFStringEncodingUTF8);
			if (cf_pm_url) {
				CFDictionarySetValue(reply, CFSTR("package-manager-url"), cf_pm_url);
				CFRelease(cf_pm_url);
			}
		}
		cf_actions = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &resolution->available_actions);
		if (cf_actions) {
			CFDictionarySetValue(reply, CFSTR("available-actions"), cf_actions);
			CFRelease(cf_actions);
		}
		cf_cancel = CFStringCreateWithCString(kCFAllocatorDefault,
			installondemand_localized_string("button.cancel", "Cancel"), kCFStringEncodingUTF8);
		if (cf_cancel) {
			CFDictionarySetValue(reply, CFSTR("button-cancel"), cf_cancel);
			CFRelease(cf_cancel);
		}
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_INSTALL_NOW) != 0) {
			cf_install_now = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.install_now", "Install Now"), kCFStringEncodingUTF8);
			if (cf_install_now) {
				CFDictionarySetValue(reply, CFSTR("button-install-now"), cf_install_now);
				CFRelease(cf_install_now);
			}
		}
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER) != 0) {
			cf_open_pm = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.open_package_manager", "Open in Package Manager"), kCFStringEncodingUTF8);
			if (cf_open_pm) {
				CFDictionarySetValue(reply, CFSTR("button-open-package-manager"), cf_open_pm);
				CFRelease(cf_open_pm);
			}
		}
		if ((resolution->available_actions & INSTALLONDEMAND_ACTION_COPY_COMMAND) != 0) {
			cf_copy_command = CFStringCreateWithCString(kCFAllocatorDefault,
				installondemand_localized_string("button.copy_command", "Copy Command"), kCFStringEncodingUTF8);
			if (cf_copy_command) {
				CFDictionarySetValue(reply, CFSTR("button-copy-command"), cf_copy_command);
				CFRelease(cf_copy_command);
			}
		}
	}

	reply_data = CFPropertyListCreateData(kCFAllocatorDefault, reply,
		kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	CFRelease(reply);
	return reply_data;
}

static CFDataRef handle_message(CFMessagePortRef local, SInt32 msgid, CFDataRef data, void *info)
{
	CFPropertyListRef plist = NULL;
	CFErrorRef error = NULL;
	installondemand_request request;
	installondemand_resolution resolution;
	CFDataRef reply_data = NULL;

	(void)local;
	(void)msgid;
	(void)info;

	if (!data) {
		return make_reply(NULL, NULL, "invalid-request");
	}
	plist = CFPropertyListCreateWithData(kCFAllocatorDefault, data, 0, NULL, &error);
	if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) {
		reply_data = make_reply(NULL, NULL, "invalid-request");
		goto out;
	}
	if (!installondemand_request_parse((CFDictionaryRef)plist, &request)) {
		reply_data = make_reply(NULL, NULL, "invalid-request");
		goto out;
	}
	installondemand_request_classify_origin(&request);
	if (!installondemand_resolve_package(&request, &resolution)) {
		reply_data = make_reply(&request, NULL, "no-package");
		goto out;
	}
	dispatch_tty_frontend(&request, &resolution);
	dispatch_uikit_frontend(&request, &resolution);
	dispatch_display_frontend(&request, &resolution);
	reply_data = make_reply(&request, &resolution,
		resolution.status[0] != '\0' ? resolution.status :
		(resolution_has_interactive_actions(&resolution) ? "suggest" : "notice"));

out:
	if (error) {
		CFRelease(error);
	}
	if (plist) {
		CFRelease(plist);
	}
	return reply_data;
}

int main(int argc, char **argv)
{
	Boolean should_free = false;
	CFMessagePortContext context = {0};
	CFStringRef service_name;
	CFMessagePortRef port;
	CFRunLoopSourceRef source;

	if (argc > 1) {
		if (strcmp(argv[1], "--uikit-prompt") == 0) {
			unsigned int available_actions = argc >= 9 ? (unsigned int)strtoul(argv[8], NULL, 10) : 0;
			return run_uikit_prompt_child(argc >= 3 ? argv[2] : NULL,
				argc >= 4 ? argv[3] : NULL,
				argc >= 5 ? argv[4] : NULL,
				argc >= 6 ? argv[5] : NULL,
				argc >= 7 ? argv[6] : NULL,
				argc >= 8 ? argv[7] : NULL,
				available_actions,
				argc >= 10 ? argv[9] : NULL,
				argc >= 11 ? argv[10] : NULL,
				argc >= 12 ? argv[11] : NULL,
				argc >= 13 ? argv[12] : NULL,
				argc >= 14 ? argv[13] : NULL);
		}
		if (strcmp(argv[1], "--test-uikit-alert") == 0) {
			return run_test_uikit_alert(argc >= 3 ? argv[2] : NULL, argc >= 4 ? argv[3] : NULL);
		}
		if (strcmp(argv[1], "--install-now") == 0) {
			return argc >= 3 ? run_install_now(argv[2]) : 64;
		}
		if (strcmp(argv[1], "--open-package-manager") == 0) {
			return argc >= 3 ? run_open_package_manager(argv[2]) : 64;
		}
	}

	(void)signal(SIGCHLD, SIG_IGN);
	service_name = CFStringCreateWithCString(kCFAllocatorDefault,
		installondemand_service_name(), kCFStringEncodingUTF8);
	if (!service_name) {
		return 1;
	}
	port = CFMessagePortCreateLocal(kCFAllocatorDefault, service_name, handle_message, &context, &should_free);
	CFRelease(service_name);
	if (!port) {
		return 2;
	}
	source = CFMessagePortCreateRunLoopSource(kCFAllocatorDefault, port, 0);
	if (!source) {
		CFRelease(port);
		return 3;
	}
	CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
	CFRunLoopRun();
	CFRelease(source);
	CFRelease(port);
	return 0;
}
