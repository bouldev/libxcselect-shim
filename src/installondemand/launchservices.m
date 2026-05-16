#include "common.h"

#import <Foundation/Foundation.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <objc/message.h>

@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (NSArray *)applicationsAvailableForOpeningURL:(NSURL *)url;
- (BOOL)openURL:(NSURL *)url withOptions:(NSDictionary *)options error:(NSError **)error;
@end

static bool url_can_be_opened(NSString *urlString)
{
	@autoreleasepool {
		NSURL *url = [NSURL URLWithString:urlString];
		LSApplicationWorkspace *workspace = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
		NSArray *applications;

		if (!url || !workspace) {
			return false;
		}
		applications = [workspace applicationsAvailableForOpeningURL:url];
		return applications.count > 0;
	}
}

bool installondemand_package_manager_url_for_package(char *url, size_t url_size, const char *package_name)
{
	const char *forced_url = getenv("INSTALLONDEMAND_FORCE_PM_URL");
	NSString *package;
	NSArray<NSString *> *candidates;

	if (!url || url_size == 0 || !package_name || package_name[0] == '\0') {
		return false;
	}
	url[0] = '\0';
	if (forced_url && forced_url[0] != '\0') {
		strlcpy(url, forced_url, url_size);
		return true;
	}
	@autoreleasepool {
		package = [NSString stringWithUTF8String:package_name];
		if (!package.length) {
			return false;
		}
		candidates = @[
			[NSString stringWithFormat:@"sileo://package/%@", package],
			[NSString stringWithFormat:@"cydia://package/%@", package],
			[NSString stringWithFormat:@"zbra://packages/%@", package],
		];
		for (NSString *candidate in candidates) {
			if (url_can_be_opened(candidate)) {
				strlcpy(url, [candidate UTF8String], url_size);
				return true;
			}
		}
	}
	return false;
}

bool installondemand_copy_to_system_pasteboard(const char *text)
{
	Class pasteboardClass;
	id pasteboard;
	id (*msg_send_id)(id, SEL);
	void (*msg_send_void_id)(id, SEL, id);

	if (!text || text[0] == '\0') {
		return false;
	}
	@autoreleasepool {
		SEL generalPasteboard = NSSelectorFromString(@"generalPasteboard");
		SEL setString = NSSelectorFromString(@"setString:");
		pasteboardClass = NSClassFromString(@"UIPasteboard");
		if (!pasteboardClass || ![pasteboardClass respondsToSelector:generalPasteboard]) {
			return false;
		}
		msg_send_id = (id (*)(id, SEL))objc_msgSend;
		msg_send_void_id = (void (*)(id, SEL, id))objc_msgSend;
		pasteboard = msg_send_id(pasteboardClass, generalPasteboard);
		if (!pasteboard || ![pasteboard respondsToSelector:setString]) {
			return false;
		}
		msg_send_void_id(pasteboard, setString, [NSString stringWithUTF8String:text]);
		return true;
	}
}

int installondemand_open_url(const char *url)
{
	const char *uiopen_path = installondemand_uiopen_path();

	if (!url || url[0] == '\0') {
		return 127;
	}
	@autoreleasepool {
		NSString *urlString = [NSString stringWithUTF8String:url];
		NSURL *nsurl = [NSURL URLWithString:urlString];
		LSApplicationWorkspace *workspace = [NSClassFromString(@"LSApplicationWorkspace") defaultWorkspace];
		NSError *error = nil;

		if (nsurl && workspace && [workspace openURL:nsurl withOptions:@{} error:&error]) {
			return 0;
		}
	}
	if (uiopen_path) {
		execl(uiopen_path, uiopen_path, url, (char *)NULL);
	}
	return 126;
}
