#include "shim_marker.h"

extern char **_NSGetProgname(void);

int main(int argc, char *argv[])
{
	xcselect_invoke_xcrun(*_NSGetProgname(), argc - 1, argv + 1, true);
}
