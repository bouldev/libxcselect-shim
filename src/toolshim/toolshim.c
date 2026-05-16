#include "toolshim.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/stat.h>

#include <xcselect_config_internal.h>

#ifndef ENABLE_CONFIG
#define ENABLE_CONFIG 0
#endif

typedef struct toolshim_provider {
	char *name;
	toolshim_provider_kind kind;
	char *package_name;
} toolshim_provider;

typedef struct toolshim_membership {
	char *tool_name;
	char *provider_name;
} toolshim_membership;

typedef struct toolshim_override {
	char *tool_name;
	bool masked;
	char *exec_name;
	char **prepend_args;
	size_t prepend_argc;
	char **append_args;
	size_t append_argc;
	char **remove_args;
	size_t remove_argc;
} toolshim_override;

typedef struct toolshim_registry {
	toolshim_provider *providers;
	size_t provider_count;
	toolshim_membership *memberships;
	size_t membership_count;
	toolshim_override *overrides;
	size_t override_count;
} toolshim_registry;

static char *toolshim_strdup(const char *value);
static char *toolshim_trim(char *value);
static void toolshim_free_string_array(char **values, size_t count);
static bool toolshim_append_string(char ***values, size_t *count, const char *value);
static void toolshim_registry_clear(toolshim_registry *registry);
static toolshim_provider *toolshim_registry_get_provider(toolshim_registry *registry, const char *name, bool create);
static toolshim_override *toolshim_registry_get_override(toolshim_registry *registry, const char *tool_name, bool create);
static bool toolshim_registry_set_membership(toolshim_registry *registry, const char *tool_name, const char *provider_name);
static toolshim_membership *toolshim_registry_find_membership(toolshim_registry *registry, const char *tool_name);
static toolshim_override *toolshim_registry_find_override(toolshim_registry *registry, const char *tool_name);
static toolshim_provider_kind toolshim_kind_from_string(const char *value);
static bool toolshim_parse_section_header(const char *line, char *section_type, size_t section_type_size, char *section_name, size_t section_name_size);
static bool toolshim_parse_key_value(char *line, char **key_out, char **value_out);
static int toolshim_compare_names(const struct dirent **left, const struct dirent **right);
static int toolshim_is_conf(const struct dirent *entry);
static bool toolshim_load_file(toolshim_registry *registry, const char *path);
static bool toolshim_load_directory(toolshim_registry *registry, const char *path);
static char **toolshim_copy_search_dirs(size_t *count_out);
static bool toolshim_resolution_copy_args(char ***dst_values, size_t *dst_count, char **src_values, size_t src_count);
static bool toolshim_append_signature_fragment(char **signature, const char *fragment);
static bool toolshim_append_file_signature(char **signature, const char *path);
static bool toolshim_append_directory_signature(char **signature, const char *path);

static char *
toolshim_strdup(const char *value)
{
	return value ? strdup(value) : NULL;
}

static char *
toolshim_trim(char *value)
{
	char *end;

	if (!value) {
		return NULL;
	}
	while (*value && isspace((unsigned char)*value)) {
		value++;
	}
	if (!*value) {
		return value;
	}
	end = value + strlen(value) - 1;
	while (end >= value && isspace((unsigned char)*end)) {
		*end-- = '\0';
	}
	return value;
}

static void
toolshim_free_string_array(char **values, size_t count)
{
	size_t i;

	if (!values) {
		return;
	}
	for (i = 0; i < count; i++) {
		free(values[i]);
	}
	free(values);
}

static bool
toolshim_append_string(char ***values, size_t *count, const char *value)
{
	char **new_values;
	char *copied;

	if (!values || !count || !value || !*value) {
		return true;
	}
	copied = strdup(value);
	if (!copied) {
		return false;
	}
	new_values = realloc(*values, (*count + 1) * sizeof(char *));
	if (!new_values) {
		free(copied);
		return false;
	}
	new_values[*count] = copied;
	*values = new_values;
	(*count)++;
	return true;
}

void
toolshim_resolution_clear(toolshim_resolution *resolution)
{
	if (!resolution) {
		return;
	}
	free(resolution->provider_name);
	free(resolution->package_name);
	free(resolution->exec_name);
	toolshim_free_string_array(resolution->prepend_args, resolution->prepend_argc);
	toolshim_free_string_array(resolution->append_args, resolution->append_argc);
	toolshim_free_string_array(resolution->remove_args, resolution->remove_argc);
	memset(resolution, 0, sizeof(*resolution));
}

static void
toolshim_registry_clear(toolshim_registry *registry)
{
	size_t i;

	if (!registry) {
		return;
	}
	for (i = 0; i < registry->provider_count; i++) {
		free(registry->providers[i].name);
		free(registry->providers[i].package_name);
	}
	free(registry->providers);
	for (i = 0; i < registry->membership_count; i++) {
		free(registry->memberships[i].tool_name);
		free(registry->memberships[i].provider_name);
	}
	free(registry->memberships);
	for (i = 0; i < registry->override_count; i++) {
		free(registry->overrides[i].tool_name);
		free(registry->overrides[i].exec_name);
		toolshim_free_string_array(registry->overrides[i].prepend_args, registry->overrides[i].prepend_argc);
		toolshim_free_string_array(registry->overrides[i].append_args, registry->overrides[i].append_argc);
		toolshim_free_string_array(registry->overrides[i].remove_args, registry->overrides[i].remove_argc);
	}
	free(registry->overrides);
	memset(registry, 0, sizeof(*registry));
}

static toolshim_provider *
toolshim_registry_get_provider(toolshim_registry *registry, const char *name, bool create)
{
	size_t i;
	toolshim_provider *new_providers;

	if (!registry || !name || !*name) {
		return NULL;
	}
	for (i = 0; i < registry->provider_count; i++) {
		if (!strcmp(registry->providers[i].name, name)) {
			return &registry->providers[i];
		}
	}
	if (!create) {
		return NULL;
	}
	new_providers = realloc(registry->providers, (registry->provider_count + 1) * sizeof(*registry->providers));
	if (!new_providers) {
		return NULL;
	}
	registry->providers = new_providers;
	memset(&registry->providers[registry->provider_count], 0, sizeof(*registry->providers));
	registry->providers[registry->provider_count].name = strdup(name);
	if (!registry->providers[registry->provider_count].name) {
		return NULL;
	}
	registry->provider_count++;
	return &registry->providers[registry->provider_count - 1];
}

static toolshim_override *
toolshim_registry_get_override(toolshim_registry *registry, const char *tool_name, bool create)
{
	size_t i;
	toolshim_override *new_overrides;

	if (!registry || !tool_name || !*tool_name) {
		return NULL;
	}
	for (i = 0; i < registry->override_count; i++) {
		if (!strcmp(registry->overrides[i].tool_name, tool_name)) {
			return &registry->overrides[i];
		}
	}
	if (!create) {
		return NULL;
	}
	new_overrides = realloc(registry->overrides, (registry->override_count + 1) * sizeof(*registry->overrides));
	if (!new_overrides) {
		return NULL;
	}
	registry->overrides = new_overrides;
	memset(&registry->overrides[registry->override_count], 0, sizeof(*registry->overrides));
	registry->overrides[registry->override_count].tool_name = strdup(tool_name);
	if (!registry->overrides[registry->override_count].tool_name) {
		return NULL;
	}
	registry->override_count++;
	return &registry->overrides[registry->override_count - 1];
}

static bool
toolshim_registry_set_membership(toolshim_registry *registry, const char *tool_name, const char *provider_name)
{
	size_t i;
	toolshim_membership *new_memberships;
	char *copied_tool_name;
	char *copied_provider_name;

	if (!registry || !tool_name || !*tool_name || !provider_name || !*provider_name) {
		return false;
	}
	for (i = 0; i < registry->membership_count; i++) {
		if (!strcmp(registry->memberships[i].tool_name, tool_name)) {
			copied_provider_name = strdup(provider_name);
			if (!copied_provider_name) {
				return false;
			}
			free(registry->memberships[i].provider_name);
			registry->memberships[i].provider_name = copied_provider_name;
			return true;
		}
	}
	new_memberships = realloc(registry->memberships, (registry->membership_count + 1) * sizeof(*registry->memberships));
	if (!new_memberships) {
		return false;
	}
	registry->memberships = new_memberships;
	memset(&registry->memberships[registry->membership_count], 0, sizeof(*registry->memberships));
	copied_tool_name = strdup(tool_name);
	copied_provider_name = strdup(provider_name);
	if (!copied_tool_name || !copied_provider_name) {
		free(copied_tool_name);
		free(copied_provider_name);
		return false;
	}
	registry->memberships[registry->membership_count].tool_name = copied_tool_name;
	registry->memberships[registry->membership_count].provider_name = copied_provider_name;
	registry->membership_count++;
	return true;
}

static toolshim_membership *
toolshim_registry_find_membership(toolshim_registry *registry, const char *tool_name)
{
	size_t i;

	if (!registry || !tool_name || !*tool_name) {
		return NULL;
	}
	for (i = 0; i < registry->membership_count; i++) {
		if (!strcmp(registry->memberships[i].tool_name, tool_name)) {
			return &registry->memberships[i];
		}
	}
	return NULL;
}

static toolshim_override *
toolshim_registry_find_override(toolshim_registry *registry, const char *tool_name)
{
	size_t i;

	if (!registry || !tool_name || !*tool_name) {
		return NULL;
	}
	for (i = 0; i < registry->override_count; i++) {
		if (!strcmp(registry->overrides[i].tool_name, tool_name)) {
			return &registry->overrides[i];
		}
	}
	return NULL;
}

const char *
toolshim_kind_name(toolshim_provider_kind kind)
{
	switch (kind) {
	case TOOLSHIM_PROVIDER_PACKAGE:
		return "package";
	case TOOLSHIM_PROVIDER_XCODE_ONLY:
		return "xcode-only";
	case TOOLSHIM_PROVIDER_CLT_UNAVAILABLE:
		return "clt-unavailable";
	case TOOLSHIM_PROVIDER_MASK:
		return "mask";
	case TOOLSHIM_PROVIDER_NONE:
	default:
		return "none";
	}
}

static toolshim_provider_kind
toolshim_kind_from_string(const char *value)
{
	if (!value || !*value) {
		return TOOLSHIM_PROVIDER_NONE;
	}
	if (!strcmp(value, "package")) {
		return TOOLSHIM_PROVIDER_PACKAGE;
	}
	if (!strcmp(value, "xcode-only")) {
		return TOOLSHIM_PROVIDER_XCODE_ONLY;
	}
	if (!strcmp(value, "clt-unavailable")) {
		return TOOLSHIM_PROVIDER_CLT_UNAVAILABLE;
	}
	if (!strcmp(value, "mask")) {
		return TOOLSHIM_PROVIDER_MASK;
	}
	return TOOLSHIM_PROVIDER_NONE;
}

static bool
toolshim_parse_section_header(const char *line, char *section_type, size_t section_type_size, char *section_name, size_t section_name_size)
{
	char buffer[512];
	char *content;
	char *space;
	char *name;
	size_t name_length;

	if (!line || line[0] != '[') {
		return false;
	}
	name_length = strlen(line);
	if (name_length < 3 || line[name_length - 1] != ']') {
		return false;
	}
	if (name_length - 2 >= sizeof(buffer)) {
		return false;
	}
	memcpy(buffer, line + 1, name_length - 2);
	buffer[name_length - 2] = '\0';
	content = toolshim_trim(buffer);
	if (!*content) {
		return false;
	}
	space = strchr(content, ' ');
	if (!space) {
		return false;
	}
	*space++ = '\0';
	space = toolshim_trim(space);
	if (*space == '"') {
		name = space + 1;
		space = strrchr(name, '"');
		if (!space) {
			return false;
		}
		*space = '\0';
	} else {
		name = space;
	}
	strlcpy(section_type, content, section_type_size);
	strlcpy(section_name, name, section_name_size);
	return section_type[0] != '\0' && section_name[0] != '\0';
}

static bool
toolshim_parse_key_value(char *line, char **key_out, char **value_out)
{
	char *separator;
	char *key;
	char *value;

	if (!key_out || !value_out || !line) {
		return false;
	}
	separator = strchr(line, '=');
	if (!separator) {
		return false;
	}
	*separator++ = '\0';
	key = toolshim_trim(line);
	value = toolshim_trim(separator);
	if (!*key) {
		return false;
	}
	*key_out = key;
	*value_out = value;
	return true;
}

static int
toolshim_compare_names(const struct dirent **left, const struct dirent **right)
{
	return strcmp((*left)->d_name, (*right)->d_name);
}

static int
toolshim_is_conf(const struct dirent *entry)
{
	size_t length;

	if (entry->d_name[0] == '.') {
		return 0;
	}
	length = strlen(entry->d_name);
	return length > 5 && strcmp(entry->d_name + length - 5, ".conf") == 0;
}

static bool
toolshim_load_file(toolshim_registry *registry, const char *path)
{
	FILE *file;
	char line[1024];
	char current_section_type[32];
	char current_section_name[256];

	file = fopen(path, "r");
	if (!file) {
		return false;
	}
	current_section_type[0] = '\0';
	current_section_name[0] = '\0';
	while (fgets(line, sizeof(line), file)) {
		char *trimmed;
		char *key;
		char *value;

		trimmed = toolshim_trim(line);
		if (!*trimmed || *trimmed == '#' || *trimmed == ';') {
			continue;
		}
		if (trimmed[0] == '[') {
			if (!toolshim_parse_section_header(trimmed, current_section_type, sizeof(current_section_type),
				    current_section_name, sizeof(current_section_name))) {
				fclose(file);
				return false;
			}
			continue;
		}
		if (!toolshim_parse_key_value(trimmed, &key, &value)) {
			fclose(file);
			return false;
		}
		if (!strcmp(current_section_type, "provider")) {
			toolshim_provider *provider;

			provider = toolshim_registry_get_provider(registry, current_section_name, true);
			if (!provider) {
				fclose(file);
				return false;
			}
			if (!strcmp(key, "kind")) {
				provider->kind = toolshim_kind_from_string(value);
			} else if (!strcmp(key, "package")) {
				char *package_name = toolshim_strdup(value);

				if (!package_name) {
					fclose(file);
					return false;
				}
				free(provider->package_name);
				provider->package_name = package_name;
			} else if (!strcmp(key, "member")) {
				if (!toolshim_registry_set_membership(registry, value, current_section_name)) {
					fclose(file);
					return false;
				}
			}
		} else if (!strcmp(current_section_type, "shim")) {
			toolshim_override *override;

			override = toolshim_registry_get_override(registry, current_section_name, true);
			if (!override) {
				fclose(file);
				return false;
			}
			if (!strcmp(key, "kind")) {
				override->masked = toolshim_kind_from_string(value) == TOOLSHIM_PROVIDER_MASK;
			} else if (!strcmp(key, "exec")) {
				char *exec_name = toolshim_strdup(value);

				if (!exec_name) {
					fclose(file);
					return false;
				}
				free(override->exec_name);
				override->exec_name = exec_name;
			} else if (!strcmp(key, "prepend_arg")) {
				if (!toolshim_append_string(&override->prepend_args, &override->prepend_argc, value)) {
					fclose(file);
					return false;
				}
			} else if (!strcmp(key, "append_arg")) {
				if (!toolshim_append_string(&override->append_args, &override->append_argc, value)) {
					fclose(file);
					return false;
				}
			} else if (!strcmp(key, "remove_arg")) {
				if (!toolshim_append_string(&override->remove_args, &override->remove_argc, value)) {
					fclose(file);
					return false;
				}
			}
		}
	}
	fclose(file);
	return true;
}

static bool
toolshim_load_directory(toolshim_registry *registry, const char *path)
{
	struct dirent **entries = NULL;
	int count;
	int i;
	char full_path[MAXPATHLEN];

	count = scandir(path, &entries, toolshim_is_conf, toolshim_compare_names);
	if (count < 0) {
		return errno == ENOENT;
	}
	for (i = 0; i < count; i++) {
		snprintf(full_path, sizeof(full_path), "%s/%s", path, entries[i]->d_name);
		if (!toolshim_load_file(registry, full_path)) {
			while (i < count) {
				free(entries[i++]);
			}
			free(entries);
			return false;
		}
		free(entries[i]);
	}
	free(entries);
	return true;
}

static char **
toolshim_copy_search_dirs(size_t *count_out)
{
	char **dirs;
	size_t count;

	if (count_out) {
		*count_out = 0;
	}
	dirs = NULL;
	count = 0;
#if ENABLE_CONFIG
	{
		char **configured_dirs = NULL;
		size_t configured_count;
		size_t i;

		configured_count = xcselect_get_config_strings("global:toolshim_dir", &configured_dirs);
		for (i = 0; i < configured_count; i++) {
			if (configured_dirs[i] && *configured_dirs[i] && !toolshim_append_string(&dirs, &count, configured_dirs[i])) {
				free(configured_dirs);
				toolshim_free_string_array(dirs, count);
				return NULL;
			}
		}
		free(configured_dirs);
	}
#endif
	if (count == 0) {
		if (!toolshim_append_string(&dirs, &count, _PATH_XCSELECT_TOOLSHIM_D)
		    || !toolshim_append_string(&dirs, &count, _PATH_XCSELECT_LOCAL_TOOLSHIM_D)) {
			toolshim_free_string_array(dirs, count);
			return NULL;
		}
	}
	if (count_out) {
		*count_out = count;
	}
	return dirs;
}

static bool
toolshim_resolution_copy_args(char ***dst_values, size_t *dst_count, char **src_values, size_t src_count)
{
	size_t i;

	if (!dst_values || !dst_count) {
		return false;
	}
	*dst_values = NULL;
	*dst_count = 0;
	for (i = 0; i < src_count; i++) {
		if (!toolshim_append_string(dst_values, dst_count, src_values[i])) {
			toolshim_free_string_array(*dst_values, *dst_count);
			*dst_values = NULL;
			*dst_count = 0;
			return false;
		}
	}
	return true;
}

bool
toolshim_lookup(const char *tool_name, toolshim_resolution *resolution)
{
	toolshim_registry registry;
	toolshim_membership *membership;
	toolshim_provider *provider;
	toolshim_override *override;
	char **dirs;
	size_t dir_count;
	size_t i;
	bool ok;
	bool found;

	if (!tool_name || !*tool_name || !resolution) {
		return false;
	}

	memset(&registry, 0, sizeof(registry));
	memset(resolution, 0, sizeof(*resolution));
	dirs = toolshim_copy_search_dirs(&dir_count);
	if (!dirs) {
		return false;
	}
	ok = true;
	for (i = 0; i < dir_count; i++) {
		if (!toolshim_load_directory(&registry, dirs[i])) {
			ok = false;
			break;
		}
	}
	toolshim_free_string_array(dirs, dir_count);
	if (!ok) {
		toolshim_registry_clear(&registry);
		return false;
	}

	override = toolshim_registry_find_override(&registry, tool_name);
	if (override && override->masked) {
		toolshim_registry_clear(&registry);
		return false;
	}

	found = false;
	membership = toolshim_registry_find_membership(&registry, tool_name);
	if (membership) {
		provider = toolshim_registry_get_provider(&registry, membership->provider_name, false);
		if (provider && provider->kind != TOOLSHIM_PROVIDER_MASK) {
			resolution->kind = provider->kind;
			resolution->provider_name = toolshim_strdup(provider->name);
			resolution->package_name = toolshim_strdup(provider->package_name);
			found = true;
		}
	}
	if (override) {
		resolution->exec_name = toolshim_strdup(override->exec_name);
		if ((override->prepend_argc && !toolshim_resolution_copy_args(&resolution->prepend_args, &resolution->prepend_argc,
			    override->prepend_args, override->prepend_argc))
		    || (override->append_argc && !toolshim_resolution_copy_args(&resolution->append_args, &resolution->append_argc,
			    override->append_args, override->append_argc))
		    || (override->remove_argc && !toolshim_resolution_copy_args(&resolution->remove_args, &resolution->remove_argc,
			    override->remove_args, override->remove_argc))) {
			toolshim_registry_clear(&registry);
			toolshim_resolution_clear(resolution);
			return false;
		}
		found = true;
	}

	toolshim_registry_clear(&registry);
	return found;
}

static bool
toolshim_append_signature_fragment(char **signature, const char *fragment)
{
	size_t existing_length;
	size_t fragment_length;
	char *joined;

	if (!signature || !fragment) {
		return false;
	}
	existing_length = (*signature && **signature) ? strlen(*signature) : 0;
	fragment_length = strlen(fragment);
	joined = malloc(existing_length + (existing_length ? 1 : 0) + fragment_length + 1);
	if (!joined) {
		return false;
	}
	joined[0] = '\0';
	if (*signature && **signature) {
		strcpy(joined, *signature);
		strcat(joined, ";");
	}
	strcat(joined, fragment);
	free(*signature);
	*signature = joined;
	return true;
}

static bool
toolshim_append_file_signature(char **signature, const char *path)
{
	struct stat st;
	char fragment[PATH_MAX + 128];

	if (!path || !*path) {
		return false;
	}
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
		return true;
	}
	snprintf(fragment, sizeof(fragment), "file:%s|%lld|%lld",
	    path, (long long)st.st_mtimespec.tv_sec, (long long)st.st_size);
	return toolshim_append_signature_fragment(signature, fragment);
}

static bool
toolshim_append_directory_signature(char **signature, const char *path)
{
	struct dirent **entries = NULL;
	int count;
	int i;
	char fragment[PATH_MAX + 32];
	char full_path[MAXPATHLEN];

	snprintf(fragment, sizeof(fragment), "dir:%s", path ? path : "");
	if (!toolshim_append_signature_fragment(signature, fragment)) {
		return false;
	}
	count = scandir(path, &entries, toolshim_is_conf, toolshim_compare_names);
	if (count < 0) {
		return errno == ENOENT;
	}
	for (i = 0; i < count; i++) {
		snprintf(full_path, sizeof(full_path), "%s/%s", path, entries[i]->d_name);
		if (!toolshim_append_file_signature(signature, full_path)) {
			while (i < count) {
				free(entries[i++]);
			}
			free(entries);
			return false;
		}
		free(entries[i]);
	}
	free(entries);
	return true;
}

char *
toolshim_get_signature(void)
{
	char *signature;
	char **dirs;
	size_t dir_count;
	size_t i;

	signature = strdup("");
	if (!signature) {
		return NULL;
	}
	dirs = toolshim_copy_search_dirs(&dir_count);
	if (!dirs) {
		free(signature);
		return NULL;
	}
	for (i = 0; i < dir_count; i++) {
		if (!toolshim_append_directory_signature(&signature, dirs[i])) {
			toolshim_free_string_array(dirs, dir_count);
			free(signature);
			return NULL;
		}
	}
	toolshim_free_string_array(dirs, dir_count);
	return signature;
}
