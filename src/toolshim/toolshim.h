#ifndef XCSELECT_TOOLSHIM_H
#define XCSELECT_TOOLSHIM_H

#include <stdbool.h>
#include <stddef.h>

typedef enum toolshim_provider_kind {
	TOOLSHIM_PROVIDER_NONE = 0,
	TOOLSHIM_PROVIDER_PACKAGE,
	TOOLSHIM_PROVIDER_XCODE_ONLY,
	TOOLSHIM_PROVIDER_CLT_UNAVAILABLE,
	TOOLSHIM_PROVIDER_MASK,
} toolshim_provider_kind;

typedef struct toolshim_resolution {
	toolshim_provider_kind kind;
	char *provider_name;
	char *package_name;
	char *exec_name;
	char **prepend_args;
	size_t prepend_argc;
	char **append_args;
	size_t append_argc;
	char **remove_args;
	size_t remove_argc;
} toolshim_resolution;

bool toolshim_lookup(const char *tool_name, toolshim_resolution *resolution);
void toolshim_resolution_clear(toolshim_resolution *resolution);
char *toolshim_get_signature(void);
const char *toolshim_kind_name(toolshim_provider_kind kind);

#endif
