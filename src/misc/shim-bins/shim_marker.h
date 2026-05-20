#ifndef __SHIM_MARKER_H__
#define __SHIM_MARKER_H__

#include <stdbool.h>
#include <stdint.h>

void xcselect_invoke_xcrun(const char *tool_name, int argc, char *argv[], bool require_xcode);

#endif
