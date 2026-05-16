#include "common.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

bool installondemand_package_manager_url_for_package(char *url, size_t url_size, const char *package_name)
{
	const char *forced_url = getenv("INSTALLONDEMAND_FORCE_PM_URL");

	if (!url || url_size == 0 || !package_name || package_name[0] == '\0') {
		return false;
	}
	url[0] = '\0';
	if (forced_url && forced_url[0] != '\0') {
		strlcpy(url, forced_url, url_size);
		return true;
	}
	return false;
}

bool installondemand_copy_to_system_pasteboard(const char *text)
{
	(void)text;
	return false;
}

int installondemand_open_url(const char *url)
{
	const char *uiopen_path = installondemand_uiopen_path();

	if (!url || url[0] == '\0' || !uiopen_path) {
		return 127;
	}
	execl(uiopen_path, uiopen_path, url, (char *)NULL);
	return 126;
}
