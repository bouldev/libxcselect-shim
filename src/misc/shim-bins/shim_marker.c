#include "shim_marker.h"

__attribute__((visibility("hidden")))
uint32_t shim_marker
	__attribute__((section("__DATA,__xcrun_shim")))
	= 0;
