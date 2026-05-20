#ifndef __INSTALLONDEMAND_COMMON_H__
#define __INSTALLONDEMAND_COMMON_H__

#include <CoreFoundation/CoreFoundation.h>
#include <stdbool.h>
#include <limits.h>
#include <stddef.h>

#define INSTALLONDEMAND_SERVICE_NAME "com.apple.dt.CommandLineTools.installondemand"
#ifndef INSTALLONDEMAND_EXEC_PATH
#define INSTALLONDEMAND_EXEC_PATH "/var/jb/opt/libxcselect-shim/libexec/installondemand.bundle/installondemand"
#endif

typedef struct installondemand_request {
	char tool_name[256];
	char origin_kind[16];
	char origin_pid[32];
	char origin_uid[32];
	char origin_pgid[32];
	char origin_sid[32];
	char origin_cwd[PATH_MAX];
	char has_tty[8];
	char tty_path[PATH_MAX];
	char tty_rdev[32];
	char uikit_pid[32];
	char uikit_service_name[256];
	char display[256];
	char xauthority[PATH_MAX];
	char wayland_display[256];
	char xdg_runtime_dir[PATH_MAX];
	char xdg_session_type[64];
	bool origin_pid_verified;
} installondemand_request;

typedef enum installondemand_action_mask {
	INSTALLONDEMAND_ACTION_CANCEL = 1u << 0,
	INSTALLONDEMAND_ACTION_INSTALL_NOW = 1u << 1,
	INSTALLONDEMAND_ACTION_OPEN_PACKAGE_MANAGER = 1u << 2,
	INSTALLONDEMAND_ACTION_COPY_COMMAND = 1u << 3
} installondemand_action_mask;

typedef enum installondemand_auth_kind {
	INSTALLONDEMAND_AUTH_NONE = 0,
	INSTALLONDEMAND_AUTH_ROOT = 1,
	INSTALLONDEMAND_AUTH_LOCALAUTH = 2
} installondemand_auth_kind;

typedef struct installondemand_resolution {
	char tool_name[256];
	char package_name[256];
	char install_command[512];
	char title[512];
	char subtitle[1024];
	char package_manager_url[512];
	char status[32];
	unsigned int available_actions;
	installondemand_auth_kind install_auth_kind;
	bool package_manager_supported;
	bool interactive_frontend_supported;
	bool direct_install_enabled;
} installondemand_resolution;

bool installondemand_request_parse(CFDictionaryRef dict, installondemand_request *request);
void installondemand_request_classify_origin(installondemand_request *request);
bool installondemand_resolve_package(const installondemand_request *request, installondemand_resolution *resolution);
const char *installondemand_localized_string(const char *key, const char *fallback);
const char *installondemand_service_name(void);
const char *installondemand_executable_path(void);
const char *installondemand_uiopen_path(void);
const char *installondemand_apt_path(void);
const char *installondemand_su_path(void);
bool installondemand_allow_direct_install(void);
bool installondemand_package_manager_url_for_package(char *url, size_t url_size, const char *package_name);
int installondemand_open_url(const char *url);
bool installondemand_copy_to_system_pasteboard(const char *text);

#endif
