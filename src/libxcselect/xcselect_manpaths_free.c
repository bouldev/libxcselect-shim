#include <xcselect.h>

XC_EXPORT
void xcselect_manpaths_free(xcselect_manpaths *xcp)
{
	if (xcp->count) {
		for (uint32_t i = 0; i != xcp->count; ++i) {
			free(xcp->paths[i]);
		}
	}
	free(xcp->paths);
}
