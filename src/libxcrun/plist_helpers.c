#include "internal.h"

CFURLRef
create_url_with_path_relative_to_base(const CFStringRef path, Boolean is_directory, char *base_path)
{
	CFURLRef base;
	CFURLRef out;

	base = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
	    (const UInt8 *)base_path, strlen(base_path), true);
	out = CFURLCreateWithFileSystemPathRelativeToBase(kCFAllocatorDefault,
	    path, kCFURLPOSIXPathStyle, is_directory, base);
	CFRelease(base);
	return out;
}

CFPropertyListRef
read_property_list(CFURLRef file_url)
{
	CFReadStreamRef stream;
	CFPropertyListRef plist;
	CFErrorRef cf_error = NULL;
	char path[MAXPATHLEN];

	stream = CFReadStreamCreateWithFile(kCFAllocatorDefault, file_url);
	if (!CFReadStreamOpen(stream)) {
		if (!CFURLGetFileSystemRepresentation(file_url, true, (UInt8 *)path, sizeof(path))) {
			path[0] = '\0';
		}
		error("Failed to open property list '%s'", path);
		CFRelease(stream);
		return NULL;
	}
	plist = CFPropertyListCreateWithStream(kCFAllocatorDefault, stream, 0, 0, NULL, &cf_error);
	CFReadStreamClose(stream);
	CFRelease(stream);
	if (!plist) {
		error_for_file("Failed to read property list '%s': %s", file_url, cf_error);
		if (cf_error) {
			CFRelease(cf_error);
		}
	}
	return plist;
}

void
error_for_file(const char *fmt, CFURLRef url, CFErrorRef cf_error)
{
	CFStringRef desc;
	CFIndex len;
	CFIndex cap;
	char path[MAXPATHLEN];
	char *text;

	if (!CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof(path))) {
		path[0] = '\0';
	}
	desc = CFErrorCopyDescription(cf_error);
	len = CFStringGetLength(desc);
	cap = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8);
	text = malloc(cap);
	CFStringGetCString(desc, text, cap, kCFStringEncodingUTF8);
	CFRelease(desc);
	error(fmt, path, text);
	free(text);
}
