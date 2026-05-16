#include <xcselect.h>
#include <os/log.h>
#if TARGET_OS_OSX
#include <libproc.h>
#endif
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>

typedef struct xcselect_origin_info {
	char origin_pid[32];
	char origin_uid[32];
	char origin_pgid[32];
	char origin_sid[32];
	char has_tty[8];
	char tty_path[PATH_MAX];
	char tty_rdev[32];
	char origin_cwd[PATH_MAX];
} xcselect_origin_info;

#ifndef __COREFOUNDATION_CFBASE__
typedef const void * CFAllocatorRef;
typedef const void * CFStringRef;
typedef const void * CFTypeRef;
typedef signed long CFIndex;
typedef unsigned long CFOptionFlags;
#endif

typedef unsigned int xcselect_CFStringEncoding;

#ifndef __COREFOUNDATION_CFDATA__
typedef const void * CFDataRef;
#endif
#ifndef __COREFOUNDATION_CFDICTIONARY__
typedef const void * CFMutableDictionaryRef;
#endif
#ifndef __COREFOUNDATION_CFPROPERTYLIST__
typedef const void * CFPropertyListRef;
typedef CFIndex CFPropertyListFormat;
#endif
#ifndef __COREFOUNDATION_CFERROR__
typedef struct __CFError * CFErrorRef;
#endif
#ifndef __COREFOUNDATION_CFMESSAGEPORT__
typedef struct __CFMessagePort * CFMessagePortRef;
typedef signed int SInt32;
typedef double CFTimeInterval;
#endif

static void xcselect_copy_string(char *dest, size_t dest_size, const char *value)
{
	if (!dest || dest_size == 0) {
		return;
	}
	if (!value) {
		dest[0] = '\0';
		return;
	}
	strlcpy(dest, value, dest_size);
}

static void xcselect_origin_capture_tty(xcselect_origin_info *info)
{
	char *tty = NULL;
	struct stat st;

	snprintf(info->origin_pid, sizeof(info->origin_pid), "%d", getpid());
	snprintf(info->origin_uid, sizeof(info->origin_uid), "%d", getuid());
	snprintf(info->origin_pgid, sizeof(info->origin_pgid), "%d", getpgrp());
	snprintf(info->origin_sid, sizeof(info->origin_sid), "%d", getsid(0));
	info->has_tty[0] = '0';
	info->has_tty[1] = '\0';
	if (isatty(STDIN_FILENO)) {
		tty = ttyname(STDIN_FILENO);
	} else if (isatty(STDOUT_FILENO)) {
		tty = ttyname(STDOUT_FILENO);
	} else if (isatty(STDERR_FILENO)) {
		tty = ttyname(STDERR_FILENO);
	}
	if (tty) {
		info->has_tty[0] = '1';
		xcselect_copy_string(info->tty_path, sizeof(info->tty_path), tty);
		if (stat(tty, &st) == 0) {
			snprintf(info->tty_rdev, sizeof(info->tty_rdev), "%llu", (unsigned long long)st.st_rdev);
		}
	}
	if (!getcwd(info->origin_cwd, sizeof(info->origin_cwd))) {
		info->origin_cwd[0] = '\0';
	}
}

static void xcselect_origin_init(xcselect_origin_info *info)
{
	memset(info, 0, sizeof(*info));
	xcselect_origin_capture_tty(info);
}

static void xcselect_dictionary_set_cstring(CFMutableDictionaryRef dict,
	CFStringRef (*CFStringCreateWithCString)(CFAllocatorRef, const char *, xcselect_CFStringEncoding),
	void (*CFDictionarySetValue)(CFMutableDictionaryRef, const void *, const void *),
	void (*CFRelease)(CFTypeRef),
	CFTypeRef *retained_objects, size_t *retained_count, size_t retained_capacity,
	const char *key, const char *value)
{
	CFStringRef cf_key;
	CFStringRef cf_value;

	if (!value || value[0] == '\0') {
		return;
	}
	cf_key = CFStringCreateWithCString(NULL, key, 0);
	cf_value = CFStringCreateWithCString(NULL, value, 0);
	if (cf_key && cf_value) {
		CFDictionarySetValue(dict, cf_key, cf_value);
		if (retained_objects && retained_count && *retained_count + 2 <= retained_capacity) {
			retained_objects[(*retained_count)++] = cf_key;
			retained_objects[(*retained_count)++] = cf_value;
			return;
		}
	}
	if (cf_key) {
		CFRelease((CFTypeRef)cf_key);
	}
	if (cf_value) {
		CFRelease((CFTypeRef)cf_value);
	}
}

static const char *xcselect_installondemand_service_name(void)
{
#if !TARGET_OS_OSX
	const char *override = getenv("INSTALLONDEMAND_SERVICE_NAME");
	if (override && override[0] != '\0') {
		return override;
	}
#endif
	return "com.apple.dt.CommandLineTools.installondemand";
}

XC_EXPORT
bool xcselect_trigger_install_request(const char *tool_name)
{
	// Never return false except CoreFoundation missing or not callable
	void *CFFunctionCall;

	CFStringRef (*CFStringCreateWithCString)(CFAllocatorRef alloc, const char *cStr, xcselect_CFStringEncoding encoding);
	void (*CFDictionarySetValue)(CFMutableDictionaryRef theDict, const void *key, const void *value);
	CFDataRef (*CFPropertyListCreateData)(CFAllocatorRef allocator, CFPropertyListRef propertyList, CFPropertyListFormat format, CFOptionFlags options, CFErrorRef *error);
	CFMutableDictionaryRef (*CFDictionaryCreateMutable)(CFAllocatorRef allocator, CFIndex capacity, const void *keyCallBacks, const void *valueCallBacks);
	CFMessagePortRef (*CFMessagePortCreateRemote)(CFAllocatorRef allocator, CFStringRef name);
	SInt32 (*CFMessagePortSendRequest)(CFMessagePortRef remote, SInt32 msgid, CFDataRef data, CFTimeInterval sendTimeout, CFTimeInterval rcvTimeout, CFStringRef replyMode, CFDataRef *returnData);
	void (*CFRelease)(CFTypeRef cf);

	os_log_t log_clt_install;

	CFMutableDictionaryRef xc_dict;

	CFFunctionCall = lazyCFSymbol("CFStringCreateWithCString");
	if (CFFunctionCall) {
		CFStringCreateWithCString = (CFStringRef (*)(CFAllocatorRef alloc, const char *cStr, xcselect_CFStringEncoding encoding))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFDictionarySetValue");
	}
	if (CFFunctionCall) {
		CFDictionarySetValue = (void (*)(CFMutableDictionaryRef theDict, const void *key, const void *value))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFPropertyListCreateData");
	}
	if (CFFunctionCall) {
		CFPropertyListCreateData = (CFDataRef (*)(CFAllocatorRef allocator, CFPropertyListRef propertyList, CFPropertyListFormat format, CFOptionFlags options, CFErrorRef *error))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFDictionaryCreateMutable");
	}
	if (CFFunctionCall) {
		CFDictionaryCreateMutable = (CFMutableDictionaryRef (*)(CFAllocatorRef allocator, CFIndex capacity, const void *keyCallBacks, const void *valueCallBacks))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFMessagePortCreateRemote");
	}
	if (CFFunctionCall) {
		CFMessagePortCreateRemote = (CFMessagePortRef (*)(CFAllocatorRef allocator, CFStringRef name))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFMessagePortSendRequest");
	}
	if (CFFunctionCall) {
		CFMessagePortSendRequest = (SInt32 (*)(CFMessagePortRef remote, SInt32 msgid, CFDataRef data, CFTimeInterval sendTimeout, CFTimeInterval rcvTimeout, CFStringRef replyMode, CFDataRef *returnData))CFFunctionCall;
		CFFunctionCall = lazyCFSymbol("CFRelease");
	}
	if (CFFunctionCall) {
		CFRelease = (void (*)(CFTypeRef cf))CFFunctionCall;
		char proc_buf[4096];
		char proc_parent[4096];
		CFTypeRef retained_objects[64];
		size_t retained_count = 0;
		size_t retained_index;
#if !TARGET_OS_OSX
		xcselect_origin_info origin_info;
#endif
		strlcpy(proc_buf, "<unknown>", sizeof(proc_buf));
#if TARGET_OS_OSX
		proc_pidpath(getpid(), proc_buf, 0x1000);
#endif
		strlcpy(proc_parent, "<unknown>", sizeof(proc_parent));
#if TARGET_OS_OSX
		proc_pidpath(getppid(), proc_parent, 0x1000);
#endif
		log_clt_install = os_log_create("com.apple.dt.CommandLineTools.installondemand", "trace");
		if (os_log_type_enabled(log_clt_install, OS_LOG_TYPE_DEFAULT)) {
			os_log(log_clt_install, "Command Line Tools installation request from '%s' (PID %d), parent process '%s' (parent PID %d)", proc_buf, getpid(), proc_parent, getppid());
		}
		os_release(log_clt_install);
		xc_dict = CFDictionaryCreateMutable(NULL, 0, NULL, NULL);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue,
			CFRelease, retained_objects, &retained_count,
			sizeof(retained_objects) / sizeof(retained_objects[0]), "tool-name", tool_name);
#if !TARGET_OS_OSX
		xcselect_origin_init(&origin_info);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-origin-pid", origin_info.origin_pid);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-origin-uid", origin_info.origin_uid);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-origin-pgid", origin_info.origin_pgid);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-origin-sid", origin_info.origin_sid);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-origin-cwd", origin_info.origin_cwd);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-has-tty", origin_info.has_tty);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-tty-path", origin_info.tty_path);
		xcselect_dictionary_set_cstring(xc_dict, CFStringCreateWithCString, CFDictionarySetValue, CFRelease, retained_objects, &retained_count, sizeof(retained_objects) / sizeof(retained_objects[0]), "xcselect-tty-rdev", origin_info.tty_rdev);
#endif
		CFErrorRef errorOutput = NULL;
		CFDataRef pData = CFPropertyListCreateData(NULL, xc_dict, 200, 0, &errorOutput);
		for (retained_index = 0; retained_index < retained_count; retained_index++) {
			CFRelease(retained_objects[retained_index]);
		}
		CFRelease(xc_dict);
		if (pData) {
			CFStringRef installondemandString = CFStringCreateWithCString(NULL, xcselect_installondemand_service_name(), 0);
			CFMessagePortRef port = CFMessagePortCreateRemote(0, installondemandString);
			if (port) {
				SInt32 stat = CFMessagePortSendRequest(port, 0, pData, 5.0, 5.0, NULL, NULL);
				CFRelease(pData);
				CFRelease(installondemandString);
				CFRelease(port);
				return stat == 0;
			}
			CFRelease(pData);
			CFRelease(installondemandString);
		}
		if (errorOutput) {
			CFRelease((CFTypeRef)errorOutput);
		}
		return false;
	}
	return (CFFunctionCall);
}
