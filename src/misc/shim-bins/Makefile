PREFIX ?= /usr
OPT_PREFIX ?= /opt/libxcselect-shim
DESTDIR ?=
INSTALL ?= install
LN ?= ln
INSTALL_SHIM_ALIASES ?= 1

SHIM_CFLAGS ?=
SHIM_PLIST_LDFLAGS = -Wl,-sectcreate,__TEXT,__info_plist,$@.plist

all: xcrun tool-shim xtool-shim

tool-shim.plist:
	sh write-info-plist.sh $@ tool-shim com.apple.dt.xcode_select.tool-shim

xtool-shim.plist:
	sh write-info-plist.sh $@ xtool-shim com.apple.dt.xcode_select.xtool-shim

tool-shim: shim_marker.c tool-shim.c tool-shim.plist
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SHIM_CFLAGS) shim_marker.c tool-shim.c \
		$(LDFLAGS) $(SHIM_PLIST_LDFLAGS) -lxcselect \
		-o $@

xtool-shim: shim_marker.c xtool-shim.c xtool-shim.plist
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SHIM_CFLAGS) shim_marker.c xtool-shim.c \
		$(LDFLAGS) $(SHIM_PLIST_LDFLAGS) -lxcselect \
		-o $@

xcrun: shim_marker.c xcrun.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SHIM_CFLAGS) shim_marker.c xcrun.c \
		$(LDFLAGS) -lxcselect \
		-o $@

install: all
	$(INSTALL) -d $(DESTDIR)$(PREFIX)/bin
	$(INSTALL) -m0755 xcrun $(DESTDIR)$(PREFIX)/bin/xcrun
	$(INSTALL) -d $(DESTDIR)$(OPT_PREFIX)/bin $(DESTDIR)$(OPT_PREFIX)/libexec $(DESTDIR)$(OPT_PREFIX)/share/shim-bins
	$(INSTALL) -m0755 tool-shim $(DESTDIR)$(OPT_PREFIX)/libexec/tool-shim
	$(INSTALL) -m0755 xtool-shim $(DESTDIR)$(OPT_PREFIX)/libexec/xtool-shim
	$(INSTALL) -m0644 tool-shim.txt $(DESTDIR)$(OPT_PREFIX)/share/shim-bins/tool-shim.txt
	$(INSTALL) -m0644 xtool-shim.txt $(DESTDIR)$(OPT_PREFIX)/share/shim-bins/xtool-shim.txt
	if [ "$(INSTALL_SHIM_ALIASES)" = 1 ]; then \
	for clt in `cat tool-shim.txt`; do \
		rm -f $(DESTDIR)$(OPT_PREFIX)/bin/$$clt; \
		$(LN) -s ../libexec/tool-shim $(DESTDIR)$(OPT_PREFIX)/bin/$$clt; \
	done; \
	for xcode in `cat xtool-shim.txt`; do \
		rm -f $(DESTDIR)$(OPT_PREFIX)/bin/$$xcode; \
		$(LN) -s ../libexec/xtool-shim $(DESTDIR)$(OPT_PREFIX)/bin/$$xcode; \
	done; \
	fi

clean:
	rm -f xcrun tool-shim xtool-shim tool-shim.plist xtool-shim.plist
