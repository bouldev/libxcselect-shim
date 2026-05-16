#ifndef XCSELECT_CONFIG_INTERNAL_H
#define XCSELECT_CONFIG_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#ifndef _PATH_XCSELECT_CONF
#define _PATH_XCSELECT_CONF "/etc/xcselect.conf"
#endif

#ifndef _PATH_XCSELECT_CONF_D
#define _PATH_XCSELECT_CONF_D "/etc/xcselect.d"
#endif

#ifndef _PATH_XCSELECT_USER_CONF_REL
#define _PATH_XCSELECT_USER_CONF_REL ".config/xcselect.conf"
#endif

#ifndef _PATH_XCSELECT_USER_CONF_D_REL
#define _PATH_XCSELECT_USER_CONF_D_REL ".config/xcselect.d"
#endif

#ifndef _PATH_XCSELECT_TOOLSHIM_D
#define _PATH_XCSELECT_TOOLSHIM_D "/usr/share/xcselect/toolshim.d"
#endif

#ifndef _PATH_XCSELECT_LOCAL_TOOLSHIM_D
#define _PATH_XCSELECT_LOCAL_TOOLSHIM_D "/usr/local/share/xcselect/toolshim.d"
#endif

#ifndef XC_HIDDEN
#define XC_HIDDEN
#endif

#ifndef XCSELECT_CONFIG_QUERY_VIS
#define XCSELECT_CONFIG_QUERY_VIS XC_HIDDEN
#endif

XC_HIDDEN int64_t xcselect_config_get_int64(const char *value);
XCSELECT_CONFIG_QUERY_VIS bool xcselect_config_get_bool(const char *value);
XC_HIDDEN void xcselect_free_config(void);
XCSELECT_CONFIG_QUERY_VIS char *xcselect_get_config_string(const char *key);
XCSELECT_CONFIG_QUERY_VIS size_t xcselect_get_config_strings(const char *key, char ***values_out);
XCSELECT_CONFIG_QUERY_VIS char **xcselect_get_config_keys_with_prefix(const char *prefix, size_t *count_out);
XCSELECT_CONFIG_QUERY_VIS char *xcselect_get_config_signature(void);

#endif
