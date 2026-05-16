#include <xcselect.h>

static char *developer_tool_bundle_ids[] = {
	"dt.Xcode",
	"dt.SourceEdit",
	"iphonesimulator",
	"dt.Instruments",
	"FileMerge",
	"itunes.connect.ApplicationLoader",
	"AccessibilityInspector",
	"RealityComposer"
};

static bool _xcselect_bundle_is_developer_tool(const char *bundle_id)
{
#if ENABLE_CONFIG && !TARGET_OS_OSX
	char *allow_any_bundles;
	char *bundle_ids;
	char *bundle_ids_copy;
	char *token;

	allow_any_bundles = xcselect_get_config_string("compat:allow_any_bundles");
	if (!allow_any_bundles) {
		allow_any_bundles = xcselect_get_config_string("allow_any_bundles");
	}
	if (allow_any_bundles && xcselect_config_get_bool(allow_any_bundles)) {
		return true;
	}
#endif
	if (bundle_id == NULL) {
		return false;
	}
	const char *suffix = NULL;
	if ((strlen(bundle_id) >= 10) && strncmp((const char*)bundle_id, (const char*)BUNDLE_PREFIX, 10) == 0) {
		suffix = bundle_id + 10;
	}
#if ENABLE_CONFIG && !TARGET_OS_OSX
	bundle_ids = xcselect_get_config_string("compat:developer_tool_bundle_ids");
	if (!bundle_ids) {
		bundle_ids = xcselect_get_config_string("developer_tool_bundle_ids");
	}
	if (bundle_ids && *bundle_ids) {
		bundle_ids_copy = strdup(bundle_ids);
		token = strtok(bundle_ids_copy, BUNDLE_SEPARATOR);
		while (token) {
			if (!strcmp(bundle_id, token) || (suffix && !strcmp(suffix, token))) {
				free(bundle_ids_copy);
				return true;
			}
			token = strtok(NULL, BUNDLE_SEPARATOR);
		}
		free(bundle_ids_copy);
	}
#endif
	if (suffix) {
		for(int i = 0; i < 8; i++) {
			if(strcmp(suffix, developer_tool_bundle_ids[i]) == 0) {
				return true;
			}
		}
	}
	return false;
}

XC_EXPORT
bool xcselect_bundle_is_developer_tool(char *bundle_id)
{
	return _xcselect_bundle_is_developer_tool(bundle_id);
}
