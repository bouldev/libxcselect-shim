XCSELECT_VER = 2397
XCRUN_VER = 67

PREFIX  := /usr
SDK ?= macosx
SYSROOT ?=
ENABLE_CONFIG ?= 0

ifeq ($(origin ENABLE_PLATFORM_EXTENSIONS), undefined)
ifneq ($(filter macosx macosx.internal,$(SDK)),)
ENABLE_PLATFORM_EXTENSIONS := 0
else
ENABLE_PLATFORM_EXTENSIONS := 1
endif
endif

CFLAGS  := -D_XC_INTN -DXCSELECT_VER=\"$(XCSELECT_VER)\" -DENABLE_CONFIG=$(ENABLE_CONFIG) -DENABLE_PLATFORM_EXTENSIONS=$(ENABLE_PLATFORM_EXTENSIONS) -I. -std=c99
LDFLAGS += -dynamiclib
CPPFLAGS :=
CONFIG_CFLAGS :=
CONFIG_LIBS :=
PLATFORM_LIBS :=
INSTALLONDEMAND_CFLAGS :=
INSTALLONDEMAND_OBJCFLAGS :=
INSTALLONDEMAND_C_SRCS :=
INSTALLONDEMAND_M_SRCS :=
INSTALLONDEMAND_LIBS :=
INSTALLONDEMAND_CONFIG_SRCS :=
INSTALLONDEMAND_CONFIG_LIBS :=
INSTALLONDEMAND_SIGN :=
XCSELECT_EXTENSION_EXPORT_CFLAGS :=
XCSELECT_CONFIG_SRCS :=
XCSELECT_CONFIG_LIBS :=
INSTALLONDEMAND_TARGETS :=
XCSELECT_EXPORTS := \
	-Wl,-exported_symbol,_xcselect_bundle_is_developer_tool \
	-Wl,-exported_symbol,_xcselect_developer_dir_matches_path \
	-Wl,-exported_symbol,_xcselect_find_developer_contents_from_path \
	-Wl,-exported_symbol,_xcselect_get_developer_dir_path \
	-Wl,-exported_symbol,_xcselect_get_manpaths \
	-Wl,-exported_symbol,_xcselect_get_version \
	-Wl,-exported_symbol,_xcselect_host_sdk_path \
	-Wl,-exported_symbol,_xcselect_invoke_xcrun \
	-Wl,-exported_symbol,_xcselect_manpaths_free \
	-Wl,-exported_symbol,_xcselect_manpaths_get_num_paths \
	-Wl,-exported_symbol,_xcselect_manpaths_get_path \
	-Wl,-exported_symbol,_xcselect_trigger_install_request
XCRUN_EXPORTS := \
	-Wl,-exported_symbol,_xcrun_get_version \
	-Wl,-exported_symbol,_xcrun_iter_manpaths \
	-Wl,-exported_symbol,_xcrun_main \
	-Wl,-exported_symbol,_xcrun_set_unknown_utility_handler
CONFIG_INCLUDE_DIR ?= /opt/homebrew/include
CONFIG_LIB_DIR ?= /opt/homebrew/lib
CONFIG_LINK_MODE ?= dynamic

ifneq ($(SYSROOT),)
CFLAGS += -isysroot $(SYSROOT)
endif

ifeq ($(ENABLE_CONFIG),1)
CONFIG_CFLAGS += -I$(CONFIG_INCLUDE_DIR)
INSTALLONDEMAND_CONFIG_SRCS += src/config/*.c
ifeq ($(CONFIG_LINK_MODE),static)
CONFIG_LIBS += $(CONFIG_LIB_DIR)/libiniparser.a
INSTALLONDEMAND_CONFIG_LIBS += $(CONFIG_LIB_DIR)/libiniparser.a
else
CONFIG_LIBS += -L$(CONFIG_LIB_DIR) -liniparser
INSTALLONDEMAND_CONFIG_LIBS += -L$(CONFIG_LIB_DIR) -liniparser
endif
endif

ifneq ($(filter macosx macosx.internal,$(SDK)),)
else
ifeq ($(ENABLE_CONFIG),1)
XCSELECT_CONFIG_SRCS += src/config/*.c
XCSELECT_CONFIG_LIBS += $(CONFIG_LIBS)
XCSELECT_EXTENSION_EXPORT_CFLAGS += -DXCSELECT_CONFIG_QUERY_VIS=XC_EXPORT
XCSELECT_EXPORTS += \
	-Wl,-exported_symbol,_xcselect_config_get_bool \
	-Wl,-exported_symbol,_xcselect_get_config_keys_with_prefix \
	-Wl,-exported_symbol,_xcselect_get_config_signature \
	-Wl,-exported_symbol,_xcselect_get_config_string \
	-Wl,-exported_symbol,_xcselect_get_config_strings
endif
XCRUN_EXPORTS += -Wl,-exported_symbol,_xcrun_resolve_host_sdk_path
endif

ifeq ($(SDK),iphoneos)
PLATFORM_LIBS += -liosexec
INSTALLONDEMAND_CFLAGS += -miphoneos-version-min=14.5
INSTALLONDEMAND_SIGN = if command -v ldid >/dev/null 2>&1; then ldid -Ssrc/installondemand/installondemand.entitlements installondemand; fi
endif

ifneq ($(filter iphoneos iphonesimulator,$(SDK)),)
INSTALLONDEMAND_M_SRCS += src/installondemand/launchservices.m
INSTALLONDEMAND_OBJCFLAGS += -fobjc-arc
INSTALLONDEMAND_LIBS += -framework Foundation -framework CoreServices -framework UIKit -lobjc
else
INSTALLONDEMAND_C_SRCS += src/installondemand/launchservices_stub.c
endif

ifeq ($(origin CC), default)
CC := xcrun --sdk $(SDK) cc
endif
ifeq ($(origin CC), undefined)
CC := xcrun --sdk $(SDK) cc
endif
DEBUG	:= 0

ifeq ($(DEBUG), 1)
CFLAGS += -g -O0
endif

.PHONY: all libxcselect libxcrun install test-macos-install-request installondemand

all: libxcselect

libxcselect:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CONFIG_CFLAGS) $(XCSELECT_EXTENSION_EXPORT_CFLAGS) src/libxcselect/*.c $(XCSELECT_CONFIG_SRCS) src/misc/is_path_xcrun_shim.c $(LDFLAGS) $(XCSELECT_CONFIG_LIBS) $(PLATFORM_LIBS) \
		-Wl,-install_name,$(PREFIX)/lib/libxcselect.dylib \
		-Wl,-current_version,1.0.0,-compatibility_version,1.0.0,-source_version,$(XCSELECT_VER) \
		$(XCSELECT_EXPORTS) \
		-o libxcselect.dylib -Wl,-no_encryption

libxcrun: libxcselect
	$(CC) $(CPPFLAGS) $(CFLAGS) -DXCRUN_VER=\"$(XCRUN_VER)\" src/libxcrun/*.c src/toolshim/*.c src/misc/is_path_xcrun_shim.c $(LDFLAGS) $(PLATFORM_LIBS) \
		-framework CoreFoundation -framework CoreServices \
		-Wl,-install_name,$(PREFIX)/lib/libxcrun.dylib \
		-Wl,-current_version,1.0.0,-compatibility_version,1.0.0,-source_version,$(XCRUN_VER) \
		$(XCRUN_EXPORTS) \
		-o libxcrun.dylib -Wl,-no_encryption

installondemand:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(CONFIG_CFLAGS) $(INSTALLONDEMAND_CFLAGS) $(INSTALLONDEMAND_OBJCFLAGS) \
		src/installondemand/localization.c src/installondemand/main.c src/installondemand/request.c \
		src/toolshim/*.c $(INSTALLONDEMAND_CONFIG_SRCS) \
		$(INSTALLONDEMAND_C_SRCS) $(INSTALLONDEMAND_M_SRCS) \
		$(INSTALLONDEMAND_LIBS) $(INSTALLONDEMAND_CONFIG_LIBS) -framework CoreFoundation \
		-o installondemand
	$(INSTALLONDEMAND_SIGN)

install: libxcselect
ifneq ($(filter macosx macosx.internal,$(SDK)),)
else
install: libxcrun installondemand
endif
	install -d $(DESTDIR)/$(PREFIX)/lib $(DESTDIR)/$(PREFIX)/include
	install -m0644 xcselect.h $(DESTDIR)/$(PREFIX)/include
	install -m0644 xcselect_private.h $(DESTDIR)/$(PREFIX)/include
	sed -i '' "/#ifdef _XC_INTN/,/\/\/ _XC_INTN/d" $(DESTDIR)/$(PREFIX)/include/xcselect_private.h
	install -m0755 libxcselect.dylib $(DESTDIR)/$(PREFIX)/lib
ifneq ($(filter macosx macosx.internal,$(SDK)),)
else
	install -m0755 libxcrun.dylib $(DESTDIR)/$(PREFIX)/lib
endif
	install -d $(DESTDIR)/etc
	install -m0644 xcselect.conf.sample $(DESTDIR)/etc
	install -d $(DESTDIR)/$(PREFIX)/share/xcselect/toolshim.d
	install -m0644 share/xcselect/toolshim.d/*.conf $(DESTDIR)/$(PREFIX)/share/xcselect/toolshim.d
ifneq ($(filter macosx macosx.internal,$(SDK)),)
else
	install -d $(DESTDIR)/$(PREFIX)/libexec/DeveloperTools
	install -m0755 installondemand $(DESTDIR)/$(PREFIX)/libexec/DeveloperTools/installondemand
	install -m0644 src/installondemand/Localizable.loctable $(DESTDIR)/$(PREFIX)/libexec/DeveloperTools/Localizable.loctable
	install -m0644 src/installondemand/installondemand.entitlements $(DESTDIR)/$(PREFIX)/libexec/DeveloperTools/installondemand.entitlements
	install -d $(DESTDIR)/var/jb/Library/LaunchAgents
	install -m0644 src/installondemand/com.apple.dt.CommandLineTools.installondemand.plist $(DESTDIR)/var/jb/Library/LaunchAgents/com.apple.dt.CommandLineTools.installondemand.plist
endif

test-macos-install-request: libxcselect
	bash testsuite/run_macos_install_request_matrix.sh
