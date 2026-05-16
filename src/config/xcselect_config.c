/*
 *  This was not part of original libxcselect.
 *  We are doing this for controlling its behavior,
 *  since most things are not capable for non-macOS.
 */
#include <stdlib.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <ctype.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <xcselect.h>

static char *
xcselect_config_strdup_tolower(const char *value)
{
	size_t length;
	char *result;

	if (!value) {
		return strdup("");
	}
	length = strlen(value);
	result = malloc(length + 1);
	if (!result) {
		return NULL;
	}
	for (size_t i = 0; i < length; i++) {
		result[i] = (char)tolower((unsigned char)value[i]);
	}
	result[length] = '\0';
	return result;
}

static void
xcselect_config_path_join(char *path_dest, size_t length, const char *path_src, const char *path_extra)
{
	size_t orig_length;

	strlcpy(path_dest, path_src, length);
	orig_length = strlen(path_dest);
	if (orig_length != 0 && path_dest[orig_length - 1] != '/' && orig_length + 1 < length) {
		path_dest[orig_length] = '/';
		path_dest[orig_length + 1] = '\0';
	}
	strlcat(path_dest, path_extra, length);
}

static char *
xcselect_config_build_user_path(const char *relative_path)
{
	const char *home;
	size_t size;
	char *result;

	home = getenv("HOME");
	if (!home || !*home) {
		return NULL;
	}
	size = strlen(home) + 1 + strlen(relative_path) + 1;
	result = malloc(size);
	if (!result) {
		return NULL;
	}
	snprintf(result, size, "%s/%s", home, relative_path);
	return result;
}

static int xcselect_config_compare_names(const struct dirent **left, const struct dirent **right);
static int xcselect_config_is_conf(const struct dirent *entry);

static char *
xcselect_config_mkentry_signature(const char *path, long long mtime, long long size)
{
	int needed;
	char *entry;

	needed = snprintf(NULL, 0, "%s|%lld|%lld", path, mtime, size);
	if (needed < 0) {
		return NULL;
	}
	entry = malloc((size_t)needed + 1);
	if (!entry) {
		return NULL;
	}
	snprintf(entry, (size_t)needed + 1, "%s|%lld|%lld", path, mtime, size);
	return entry;
}

static bool
xcselect_config_append_file_signature(char **signature, const char *path)
{
	struct stat st;
	char *entry;
	char *joined;

	if (!signature || !path || !*path) {
		return false;
	}
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
		return true;
	}
	entry = xcselect_config_mkentry_signature(path, (long long)st.st_mtimespec.tv_sec, (long long)st.st_size);
	if (!entry) {
		return false;
	}
	if (!*signature || !**signature) {
		free(*signature);
		*signature = entry;
		return true;
	}
	joined = malloc(strlen(*signature) + 1 + strlen(entry) + 1);
	if (joined) {
		snprintf(joined, strlen(*signature) + 1 + strlen(entry) + 1, "%s;%s", *signature, entry);
	}
	free(entry);
	if (!joined) {
		return false;
	}
	free(*signature);
	*signature = joined;
	return true;
}

static bool
xcselect_config_append_directory_signature(char **signature, const char *path)
{
	struct dirent **entries = NULL;
	int count;
	int i;
	char full_path[MAXPATHLEN];

	if (!signature || !path || !*path) {
		return false;
	}
	count = scandir(path, &entries, xcselect_config_is_conf, xcselect_config_compare_names);
	if (count < 0) {
		return errno == ENOENT;
	}
	for (i = 0; i < count; i++) {
		xcselect_config_path_join(full_path, sizeof(full_path), path, entries[i]->d_name);
		if (!xcselect_config_append_file_signature(signature, full_path)) {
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

#if ENABLE_CONFIG
#include <iniparser/iniparser.h>

static struct {
	char ***config_entries;
	bool config_available;
} xcselect_config = {NULL, true};

static void
xcselect_config_reset_entries(void)
{
	if (xcselect_config.config_entries) {
		for (char ***item = xcselect_config.config_entries; *item != NULL; item++) {
			char **p = *item;
			free(p[0]);
			free(p[1]);
			free(p);
		}
		free(xcselect_config.config_entries);
		xcselect_config.config_entries = NULL;
	}
}

static bool
xcselect_config_append_entry(char *key, char *value)
{
	int config_item_index = 0;
	int config_arr_size = 0;
	char **current_item;
	bool allow_multiple;

	if (!xcselect_config.config_entries) {
		xcselect_config.config_entries = calloc(32, sizeof(void *));
		if (!xcselect_config.config_entries) {
			return false;
		}
	}

	allow_multiple = (strstr(key, ":apply.append_arg") != NULL)
	    || (strstr(key, ":apply.prepend_arg") != NULL)
	    || (strstr(key, ":apply.remove_arg") != NULL)
	    || (strstr(key, ":append_arg.") != NULL)
	    || (strstr(key, ":alias") != NULL)
	    || (strstr(key, ":manpath") != NULL)
	    || (strstr(key, ":sdk_search_path") != NULL)
	    || (strstr(key, ":tool_search_path") != NULL)
	    || (strcmp(key, "global:toolshim_dir") == 0);

	while (xcselect_config.config_entries[config_item_index] != NULL) {
		if (!allow_multiple && strcmp(xcselect_config.config_entries[config_item_index][0], key) == 0) {
			free(xcselect_config.config_entries[config_item_index][1]);
			xcselect_config.config_entries[config_item_index][1] = value;
			free(key);
			return true;
		}
		config_item_index++;
	}

	while (xcselect_config.config_entries[config_arr_size] != NULL) {
		config_arr_size++;
	}
	config_arr_size++;
	if ((config_item_index + 1) >= config_arr_size) {
		int new_size = config_arr_size + 32;
		char ***new_entries = realloc(xcselect_config.config_entries, new_size * sizeof(void *));
		if (!new_entries) {
			return false;
		}
		memset(new_entries + config_arr_size, 0, (new_size - config_arr_size) * sizeof(void *));
		xcselect_config.config_entries = new_entries;
	}

	current_item = calloc(2, sizeof(char *));
	if (!current_item) {
		return false;
	}
	current_item[0] = key;
	current_item[1] = value;
	xcselect_config.config_entries[config_item_index] = current_item;
	return true;
}

static char *
xcselect_config_normalize_key(const char *key)
{
	char *normalized;
	char *section;
	char *name;
	char *field;

	if (!key) {
		return NULL;
	}
	if (!strchr(key, ':')) {
		return strdup(key);
	}

	normalized = strdup(key);
	if (!normalized) {
		return NULL;
	}
	section = normalized;
	name = strchr(section, ':');
	*name++ = '\0';
	field = strchr(name, ':');
	if (!field) {
		size_t result_len = strlen(section) + 1 + strlen(name) + 1;
		char *result = malloc(result_len);
		snprintf(result, result_len, "%s:%s", section, name);
		free(normalized);
		return result;
	}
	*field++ = '\0';
	{
		size_t result_len = strlen(section) + 1 + strlen(name) + 1 + strlen(field) + 1;
		char *result = malloc(result_len);
		snprintf(result, result_len, "%s:%s:%s", section, name, field);
		free(normalized);
		return result;
	}
}

static char *
xcselect_config_normalize_field(const char *field)
{
	char *result;
	char *env_marker;
	size_t prefix_length;
	size_t suffix_length;
	char *lower_prefix;

	if (!field) {
		return NULL;
	}
	env_marker = strstr(field, "apply.env.");
	if (!env_marker) {
		return xcselect_config_strdup_tolower(field);
	}

	prefix_length = (size_t)(env_marker - field) + strlen("apply.env.");
	suffix_length = strlen(field) - prefix_length;
	lower_prefix = strndup(field, prefix_length);
	if (!lower_prefix) {
		return NULL;
	}
	for (size_t i = 0; i < prefix_length; i++) {
		lower_prefix[i] = (char)tolower((unsigned char)lower_prefix[i]);
	}
	result = malloc(prefix_length + suffix_length + 1);
	if (!result) {
		free(lower_prefix);
		return NULL;
	}
	memcpy(result, lower_prefix, prefix_length);
	memcpy(result + prefix_length, field + prefix_length, suffix_length);
	result[prefix_length + suffix_length] = '\0';
	free(lower_prefix);
	return result;
}

static char *
xcselect_config_normalize_section(const char *section)
{
	return xcselect_config_strdup_tolower(section);
}

static bool
xcselect_config_parse_raw_file(const char *path)
{
	FILE *file;
	char *line;
	size_t linecap;
	ssize_t linelen;
	char current_section[512];

	file = fopen(path, "r");
	if (!file) {
		return false;
	}
	current_section[0] = '\0';
	line = NULL;
	linecap = 0;
	while ((linelen = getline(&line, &linecap, file)) != -1) {
		char *cursor;
		char *line_end;

		cursor = line;
		while (*cursor && isspace((unsigned char)*cursor)) {
			cursor++;
		}
		if (!*cursor || *cursor == '#' || *cursor == ';') {
			continue;
		}
		line_end = cursor + strlen(cursor);
		while (line_end > cursor && isspace((unsigned char)line_end[-1])) {
			*--line_end = '\0';
		}
		if (*cursor == '[') {
			char *close = strrchr(cursor, ']');
			if (!close) {
				fclose(file);
				free(line);
				return false;
			}
			*close = '\0';
			strlcpy(current_section, cursor + 1, sizeof(current_section));
			continue;
		}

		{
			char *equals = strchr(cursor, '=');
			char *key;
			char *value;
			char *normalized_key = NULL;
			char *copied_value = NULL;

			if (!equals) {
				fclose(file);
				free(line);
				return false;
			}
			*equals = '\0';
			key = cursor;
			value = equals + 1;
			while (*value && isspace((unsigned char)*value)) {
				value++;
			}
			line_end = key + strlen(key);
			while (line_end > key && isspace((unsigned char)line_end[-1])) {
				*--line_end = '\0';
			}
			line_end = value + strlen(value);
			while (line_end > value && isspace((unsigned char)line_end[-1])) {
				*--line_end = '\0';
			}

			if (*current_section) {
				char *normalized_section;
				char *normalized_field;

				normalized_section = xcselect_config_normalize_section(current_section);
				normalized_field = xcselect_config_normalize_field(key);
				if (normalized_section && normalized_field) {
					char section_key[1536];
					if (strchr(current_section, ' ')) {
						const char *space = strchr(normalized_section, ' ');
						char section_type[128];
						char section_name[512];

						snprintf(section_type, sizeof(section_type), "%.*s", (int)(space - normalized_section), normalized_section);
						if (space[1] == '\"') {
							size_t name_length = strlen(space + 1);
							snprintf(section_name, sizeof(section_name), "%.*s", (int)(name_length - 2), space + 2);
						} else {
							strlcpy(section_name, space + 1, sizeof(section_name));
						}
						snprintf(section_key, sizeof(section_key), "%s:%s:%s", section_type, section_name, normalized_field);
					} else {
						snprintf(section_key, sizeof(section_key), "%s:%s", normalized_section, normalized_field);
					}
					normalized_key = xcselect_config_normalize_key(section_key);
				}
				free(normalized_section);
				free(normalized_field);
			} else {
				normalized_key = xcselect_config_normalize_key(key);
			}

			copied_value = strdup(value);
			if (!normalized_key || !copied_value || !xcselect_config_append_entry(normalized_key, copied_value)) {
				free(normalized_key);
				free(copied_value);
				fclose(file);
				free(line);
				return false;
			}
		}
	}

	fclose(file);
	free(line);
	return true;
}

static bool
xcselect_config_load_dictionary(dictionary *dict)
{
	int i;

	for (i = 0; i < iniparser_getnsec(dict); i++) {
		const char *section = iniparser_getsecname(dict, i);
		int nkeys;
		int j;
		const char **keys;

		nkeys = iniparser_getsecnkeys(dict, section);
		if (nkeys <= 0) {
			continue;
		}
		keys = calloc((size_t)nkeys, sizeof(char *));
		if (!keys) {
			return false;
		}
		if (!iniparser_getseckeys(dict, section, keys)) {
			free(keys);
			return false;
		}
		for (j = 0; j < nkeys; j++) {
			const char *full_key = keys[j];
			const char *value = iniparser_getstring(dict, full_key, NULL);
			char *normalized_key;
			char *copied_value;
			const char *field;

			field = strchr(full_key, ':');
			if (!field) {
				continue;
			}
			field++;

			if (strchr(section, ' ')) {
				const char *space = strchr(section, ' ');
				char section_type[128];
				char section_name[512];
				char section_key[1024];
				size_t name_length;

				snprintf(section_type, sizeof(section_type), "%.*s", (int)(space - section), section);
				name_length = strlen(space + 1);
				if (name_length >= 2 && space[1] == '"' && space[name_length] == '"') {
					snprintf(section_name, sizeof(section_name), "%.*s", (int)(name_length - 2), space + 2);
				} else {
					strlcpy(section_name, space + 1, sizeof(section_name));
				}
				snprintf(section_key, sizeof(section_key), "%s:%s:%s", section_type, section_name, field);
				normalized_key = xcselect_config_normalize_key(section_key);
			} else {
				char section_key[1024];
				snprintf(section_key, sizeof(section_key), "%s:%s", section, field);
				normalized_key = xcselect_config_normalize_key(section_key);
			}
			copied_value = strdup(value ? value : "");
			if (!normalized_key || !copied_value || !xcselect_config_append_entry(normalized_key, copied_value)) {
				free(normalized_key);
				free(copied_value);
				free(keys);
				return false;
			}
		}
		free(keys);
	}

	return true;
}

static bool
xcselect_config_parse_file(const char *path)
{
	dictionary *dict;

	dict = iniparser_load(path);
	if (!dict) {
		return false;
	}
	iniparser_freedict(dict);
	return xcselect_config_parse_raw_file(path);
}

static int
xcselect_config_compare_names(const struct dirent **left, const struct dirent **right)
{
	return strcmp((*left)->d_name, (*right)->d_name);
}

static int
xcselect_config_is_conf(const struct dirent *entry)
{
	size_t length;

	if (entry->d_name[0] == '.') {
		return 0;
	}
	length = strlen(entry->d_name);
	return length > 5 && strcmp(entry->d_name + length - 5, ".conf") == 0;
}

static bool
xcselect_config_load_directory(const char *path)
{
	struct dirent **entries = NULL;
	int count;
	int i;
	char full_path[MAXPATHLEN];

	count = scandir(path, &entries, xcselect_config_is_conf, xcselect_config_compare_names);
	if (count < 0) {
		if (errno == ENOENT) {
			return true;
		}
		return false;
	}
	for (i = 0; i < count; i++) {
		xcselect_config_path_join(full_path, sizeof(full_path), path, entries[i]->d_name);
		if (!xcselect_config_parse_file(full_path)) {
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

static void
xcselect_config_load(void)
{
	struct stat st;
	bool loaded_any = false;
	char *user_conf_path;
	char *user_conf_d_path;

	xcselect_config.config_available = true;
	xcselect_config_reset_entries();
	xcselect_config.config_entries = calloc(32, sizeof(void *));
	if (!xcselect_config.config_entries) {
		xcselect_config.config_available = false;
		return;
	}

	if (!stat(_PATH_XCSELECT_CONF, &st)) {
		if (!xcselect_config_parse_file(_PATH_XCSELECT_CONF)) {
			xcselect_config.config_available = false;
			return;
		}
		loaded_any = true;
	}

	if (!xcselect_config_load_directory(_PATH_XCSELECT_CONF_D)) {
		xcselect_config.config_available = false;
		return;
	}

	if (!stat(_PATH_XCSELECT_CONF_D, &st) && S_ISDIR(st.st_mode)) {
		loaded_any = true;
	}

	user_conf_path = xcselect_config_build_user_path(_PATH_XCSELECT_USER_CONF_REL);
	if (user_conf_path && !stat(user_conf_path, &st)) {
		if (!xcselect_config_parse_file(user_conf_path)) {
			free(user_conf_path);
			xcselect_config.config_available = false;
			return;
		}
		loaded_any = true;
	}
	free(user_conf_path);

	user_conf_d_path = xcselect_config_build_user_path(_PATH_XCSELECT_USER_CONF_D_REL);
	if (user_conf_d_path) {
		if (!xcselect_config_load_directory(user_conf_d_path)) {
			free(user_conf_d_path);
			xcselect_config.config_available = false;
			return;
		}
		if (!stat(user_conf_d_path, &st) && S_ISDIR(st.st_mode)) {
			loaded_any = true;
		}
	}
	free(user_conf_d_path);

	if (!loaded_any) {
		xcselect_config.config_available = false;
	}
}
#endif

XC_HIDDEN
int64_t xcselect_config_get_int64(const char *value)
{
	char *buf;
	int64_t ret;
	if (value) {
		if (ret = strtol(value, &buf, 10), *buf != '\0') {
			if (errno == EINVAL)
				fprintf(stderr, "Syntax error: Configure value `%s' is not numeric (%s)", value, strerror(errno));
			if (errno == ERANGE)
				fprintf(stderr, "Syntax error: Configure value `%s' out of range (%s)", value, strerror(errno));
			return 0;
		}
	}
	return ret;
}

XCSELECT_CONFIG_QUERY_VIS
bool xcselect_config_get_bool(const char *value)
{
	const char *str_true[] = {"allow", "true", "yes", "1", "a", "t", "y"};
	const char *str_false[] = {"deny", "false", "no", "0", "d", "f", "n"};
	int i = 0;
	char *value_lower = xcselect_config_strdup_tolower(value);

	if (value && value_lower) {
		size_t str_true_length = sizeof(str_true) / sizeof(str_true[0]);
		size_t str_false_length = sizeof(str_false) / sizeof(str_false[0]);

		do {
			if (i < (int)str_true_length && strcmp(value_lower, str_true[i]) == 0) {
				free(value_lower);
				return true;
			}
			if (i < (int)str_false_length && strcmp(value_lower, str_false[i]) == 0) {
				free(value_lower);
				return false;
			}
			i++;
		} while (i < (int)str_true_length || i < (int)str_false_length);
	}

	if (value_lower && strlen(value_lower) > 0) {
		free(value_lower);
		return true;
	}
	free(value_lower);
	return false;
}

XC_HIDDEN
void xcselect_free_config()
{
#if ENABLE_CONFIG
	xcselect_config.config_available = true;
	xcselect_config_reset_entries();
#endif
}

XCSELECT_CONFIG_QUERY_VIS
char *xcselect_get_config_string(const char *key)
{
#if ENABLE_CONFIG
	char *normalized_key;

	if (xcselect_config.config_available && !xcselect_config.config_entries) {
		xcselect_config_load();
	}
	if (!xcselect_config.config_available) return NULL;

	normalized_key = xcselect_config_normalize_key(key);
	if (!normalized_key) {
		return NULL;
	}

	for (char ***item_group_ptr = xcselect_config.config_entries; *item_group_ptr != NULL; item_group_ptr++) {
		char **item_group = *item_group_ptr;
		if (strcmp(item_group[0], normalized_key) == 0) {
			free(normalized_key);
			return item_group[1];
		}
	}
	free(normalized_key);
	return NULL;
#else
	(void)key;
	return NULL;
#endif
}

XCSELECT_CONFIG_QUERY_VIS
size_t xcselect_get_config_strings(const char *key, char ***values_out)
{
#if ENABLE_CONFIG
	char *normalized_key;
	char **values;
	size_t count;

	if (!values_out) {
		return 0;
	}
	*values_out = NULL;
	if (xcselect_config.config_available && !xcselect_config.config_entries) {
		xcselect_config_load();
	}
	if (!xcselect_config.config_available) {
		return 0;
	}

	normalized_key = xcselect_config_normalize_key(key);
	if (!normalized_key) {
		return 0;
	}

	values = NULL;
	count = 0;
	for (char ***item_group_ptr = xcselect_config.config_entries; *item_group_ptr != NULL; item_group_ptr++) {
		char **item_group = *item_group_ptr;
		if (strcmp(item_group[0], normalized_key) == 0) {
			char **new_values = realloc(values, (count + 1) * sizeof(char *));
			if (!new_values) {
				free(values);
				free(normalized_key);
				return 0;
			}
			values = new_values;
			values[count++] = item_group[1];
		}
	}
	free(normalized_key);
	*values_out = values;
	return count;
#else
	(void)key;
	(void)values_out;
	return 0;
#endif
}

XCSELECT_CONFIG_QUERY_VIS
char **xcselect_get_config_keys_with_prefix(const char *prefix, size_t *count_out)
{
#if ENABLE_CONFIG
	size_t count;
	size_t prefix_length;
	char **keys;

	if (count_out) {
		*count_out = 0;
	}
	if (xcselect_config.config_available && !xcselect_config.config_entries) {
		xcselect_config_load();
	}
	if (!xcselect_config.config_available || !prefix) {
		return NULL;
	}

	count = 0;
	keys = NULL;
	prefix_length = strlen(prefix);
	for (char ***item_group_ptr = xcselect_config.config_entries; *item_group_ptr != NULL; item_group_ptr++) {
		char **item_group = *item_group_ptr;
		bool exists = false;

		if (strncmp(item_group[0], prefix, prefix_length) != 0) {
			continue;
		}
		for (size_t i = 0; i < count; i++) {
			if (!strcmp(keys[i], item_group[0])) {
				exists = true;
				break;
			}
		}
		if (!exists) {
			char **new_keys = realloc(keys, (count + 1) * sizeof(char *));
			if (!new_keys) {
				for (size_t i = 0; i < count; i++) {
					free(keys[i]);
				}
				free(keys);
				return NULL;
			}
			keys = new_keys;
			keys[count++] = strdup(item_group[0]);
		}
	}
	if (count_out) {
		*count_out = count;
	}
	return keys;
#else
	(void)prefix;
	(void)count_out;
	return NULL;
#endif
}

XCSELECT_CONFIG_QUERY_VIS
char *xcselect_get_config_signature(void)
{
#if ENABLE_CONFIG
	char *signature;
	char *user_conf_path;
	char *user_conf_d_path;

	signature = strdup("");
	if (!signature) {
		return NULL;
	}
	if (!xcselect_config_append_file_signature(&signature, _PATH_XCSELECT_CONF)) {
		free(signature);
		return NULL;
	}
	if (!xcselect_config_append_directory_signature(&signature, _PATH_XCSELECT_CONF_D)) {
		free(signature);
		return NULL;
	}
	user_conf_path = xcselect_config_build_user_path(_PATH_XCSELECT_USER_CONF_REL);
	if (user_conf_path) {
		if (!xcselect_config_append_file_signature(&signature, user_conf_path)) {
			free(user_conf_path);
			free(signature);
			return NULL;
		}
		free(user_conf_path);
	}
	user_conf_d_path = xcselect_config_build_user_path(_PATH_XCSELECT_USER_CONF_D_REL);
	if (user_conf_d_path) {
		if (!xcselect_config_append_directory_signature(&signature, user_conf_d_path)) {
			free(user_conf_d_path);
			free(signature);
			return NULL;
		}
		free(user_conf_d_path);
	}
	return signature;
#else
	return strdup("");
#endif
}
