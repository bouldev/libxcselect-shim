#include <string.h>
#include "shim_marker.h"

extern char **_NSGetProgname(void);

int main(int argc, char *argv[])
{
	char *progname = *_NSGetProgname();
	char *tool_name = "clang";

	if (strcmp(progname, "cc") && strcmp(progname, "llvm-gcc")) {
		if (!strcmp(progname, "c++") || (tool_name = progname, !strcmp(progname, "llvm-g++"))) {
			tool_name = "clang++";
		}
	}

	xcselect_invoke_xcrun(tool_name, argc - 1, argv + 1, false);
}
