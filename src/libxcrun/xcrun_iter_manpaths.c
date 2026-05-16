#include <CoreServices/CoreServices.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

XC_EXPORT
void
xcrun_iter_manpaths(char *developer_dir, const char *sdk_name, xcrun_manpath_iterator_t cb)
{
	struct xcinfocache *cache;
	char path[MAXPATHLEN];
	char *sdkroot;
#if TARGET_OS_OSX
	CFURLRef sdksettings_url;
	CFPropertyListRef property_list;
	CFArrayRef toolchains;
	CFMutableDictionaryRef toolchain_urls;
	CFIndex count;
	CFURLRef toolchains_url;
	const void *value;
	CFArrayRef properties;
	CFURLEnumeratorRef enumerator;
	CFURLEnumeratorResult next_url;
	CFURLRef url;
	CFErrorRef error;
	CFTypeRef type_identifier;
	CFURLRef info_url;
	CFPropertyListRef toolchain_info;
	CFTypeRef identifier;
	CFRange range;
	CFIndex i;
	CFURLRef toolchain_url;
#endif

	cache = xcinfocache_create(developer_dir);
	if (!cache) {
		exit(74);
	}
	if (sdk_name) {
		xcinfocache_set_sdkroot(cache, sdk_name);
	}
	if (xcinfocache_open_cache(cache, false, false, false)) {
		xcrun_call_manpath_iter_with_prefix(developer_dir, cb);
		strlcpy(path, developer_dir, sizeof(path));
		path_append(path, "Toolchains/XcodeDefault.xctoolchain");
		xcrun_call_manpath_iter_with_prefix(path, cb);
		xcinfocache_free(cache);
		return;
	}

	xcinfocache_resolve_sdkroot(cache, NULL, false);
	sdkroot = cache->sdkroot;
	xcrun_call_manpath_iter_with_prefix(sdkroot, cb);
	xcrun_call_manpath_iter_with_prefix(cache->platform_path, cb);
	xcrun_call_manpath_iter_with_prefix(developer_dir, cb);

#if !TARGET_OS_OSX
#if ENABLE_CONFIG
	{
		char **configured_manpaths;
		size_t manpath_count;
		size_t i;
		char key[1024];
		const char *profile_name;
		const char *toolchain_name;

		profile_name = (cache->profile && *cache->profile) ? cache->profile : "default";
		toolchain_name = (cache->toolchains && *cache->toolchains) ? cache->toolchains : NULL;

		snprintf(key, sizeof(key), "profile:%s:manpath", profile_name);
		manpath_count = xcselect_get_config_strings(key, &configured_manpaths);
		for (i = 0; i < manpath_count; i++) {
			if (configured_manpaths[i] && *configured_manpaths[i]) {
				cb(configured_manpaths[i]);
			}
		}
		free(configured_manpaths);

		if (toolchain_name) {
			snprintf(key, sizeof(key), "toolchain:%s:manpath", toolchain_name);
			manpath_count = xcselect_get_config_strings(key, &configured_manpaths);
			for (i = 0; i < manpath_count; i++) {
				if (configured_manpaths[i] && *configured_manpaths[i]) {
					cb(configured_manpaths[i]);
				}
			}
			free(configured_manpaths);
		}

		manpath_count = xcselect_get_config_strings("global:manpath", &configured_manpaths);
		for (i = 0; i < manpath_count; i++) {
			if (configured_manpaths[i] && *configured_manpaths[i]) {
				cb(configured_manpaths[i]);
			}
		}
		free(configured_manpaths);
	}
#endif
#endif

#if TARGET_OS_OSX
	sdksettings_url = create_url_with_path_relative_to_base(CFSTR("SDKSettings.plist"), false, sdkroot);
	property_list = read_property_list(sdksettings_url);
	CFRelease(sdksettings_url);
	if (property_list) {
		toolchains = (CFArrayRef)CFDictionaryGetValue((CFDictionaryRef)property_list, CFSTR("Toolchains"));
		if (toolchains) {
			toolchain_urls = CFDictionaryCreateMutable(
			    kCFAllocatorDefault,
			    0,
			    &kCFCopyStringDictionaryKeyCallBacks,
			    &kCFTypeDictionaryValueCallBacks);
			count = CFArrayGetCount(toolchains);
			toolchains_url = create_url_with_path_relative_to_base(CFSTR("Toolchains"), true, developer_dir);
			value = kCFURLTypeIdentifierKey;
			properties = CFArrayCreate(kCFAllocatorDefault, &value, 1, &kCFTypeArrayCallBacks);
			enumerator = CFURLEnumeratorCreateForDirectoryURL(kCFAllocatorDefault, toolchains_url, 0, properties);
			CFRelease(properties);
			while (1) {
				next_url = CFURLEnumeratorGetNextURL(enumerator, &url, &error);
				if (next_url == kCFURLEnumeratorError) {
					error_for_file("Error while enumerating '%s': %s", toolchains_url, error);
					continue;
				}
				if (next_url == kCFURLEnumeratorEnd) {
					break;
				}
				if (CFURLCopyResourcePropertyForKey(url, kCFURLTypeIdentifierKey, &type_identifier, &error)) {
					if (type_identifier) {
						if (UTTypeConformsTo((CFStringRef)type_identifier, CFSTR("com.apple.dt.document.toolchain"))) {
							info_url = CFURLCreateWithFileSystemPathRelativeToBase(
							    kCFAllocatorDefault,
							    CFSTR("ToolchainInfo.plist"),
							    kCFURLPOSIXPathStyle,
							    false,
							    url);
							toolchain_info = read_property_list(info_url);
							CFRelease(info_url);
							if (toolchain_info) {
								identifier = CFDictionaryGetValue((CFDictionaryRef)toolchain_info, CFSTR("Identifier"));
								if (identifier) {
									range.location = 0;
									range.length = count;
									if (CFArrayContainsValue(toolchains, range, identifier)) {
										CFDictionarySetValue(toolchain_urls, identifier, url);
									}
								}
								CFRelease(toolchain_info);
							}
						}
						CFRelease(type_identifier);
					}
				} else {
					error_for_file("Error getting type identifier from '%s': %s", url, error);
				}
			}
			CFRelease(toolchains_url);
			CFRelease(enumerator);
			if (count >= 1) {
				for (i = 0; i != count; ++i) {
					identifier = CFArrayGetValueAtIndex(toolchains, i);
					toolchain_url = (CFURLRef)CFDictionaryGetValue(toolchain_urls, identifier);
					if (toolchain_url && CFURLGetFileSystemRepresentation(toolchain_url, true, (UInt8 *)path, sizeof(path))) {
						xcrun_call_manpath_iter_with_prefix(path, cb);
					}
				}
			}
			CFRelease(toolchain_urls);
		}
		CFRelease(property_list);
	}

	strlcpy(path, developer_dir, sizeof(path));
	path_append(path, "Toolchains/XcodeDefault.xctoolchain");
	xcrun_call_manpath_iter_with_prefix(path, cb);
#endif
	xcinfocache_free(cache);
}
