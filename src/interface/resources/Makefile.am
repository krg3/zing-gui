SUBDIRS = blukis classic cyril default flatzilla lone minimal opencrystal sun tango

CLEANFILES = filezilla.o

resourcesdir = $(pkgdatadir)/resources
dist_resources_DATA = \
	defaultfilters.xml \
	finished.wav

fdtresourcesdir = $(resourcesdir)/fdt
dist_fdtresources_DATA = \
	fdt/fdt.jar \
	fdt/LICENSE.md \
	fdt/LICENSE_GANYMED_SSH2.txt

resources16dir = $(pkgdatadir)/resources/16x16
dist_resources16_DATA = \
	16x16/filezilla.png \
	16x16/throbber.gif \
	16x16/unknown.png

resources20dir = $(pkgdatadir)/resources/20x20
dist_resources20_DATA = 20x20/unknown.png

resources24dir = $(pkgdatadir)/resources/24x24
dist_resources24_DATA = 24x24/unknown.png

resources32dir = $(pkgdatadir)/resources/32x32
dist_resources32_DATA = 32x32/filezilla.png

resources48dir = $(pkgdatadir)/resources/48x48
dist_resources48_DATA = 48x48/filezilla.png

resources480dir = $(pkgdatadir)/resources/480x480
dist_resources480_DATA = 480x480/filezilla.png

if USE_RESOURCEFILE
nodist_noinst_DATA = filezilla.o

filezilla.o: $(srcdir)/filezilla.rc $(srcdir)/windows_manifest.xml version.rc
	@if [ -f $@~ ]; then rm $@~; fi
	@WINDRES@ --include-dir=. --include-dir=$(srcdir) $(srcdir)/filezilla.rc -D GNU_WINDRES -D HAS_VERSIONRC $@~ || rm $@~
	@if [ -f $@ ]; then rm $@; fi
	mv $@~ $@
endif

dist_noinst_DATA = \
	filezilla.rc \
	FileZilla.ico \
	FileZilla.icns \
	filezilla.entitlements \
	MacInfo.plist.in \
	version.rc.in \
	windows_manifest.xml

if MACAPPBUNDLE
mac-copy-resources: $(dist_resources_DATA) $(dist_fdtresources_DATA)
	cp MacInfo.plist $(top_builddir)/zing-gui.app/Contents/Info.plist
	cp $(srcdir)/FileZilla.icns $(top_builddir)/zing-gui.app/Contents/Resources/FileZilla.icns

	for i in $(dist_resources_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources"; \
	done
	$(MKDIR_P) "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/fdt"
	for i in $(dist_fdtresources_DATA); do \
		cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/fdt" || exit 1; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/16x16"
	for i in $(dist_resources16_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/16x16"; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/20x20"
	for i in $(dist_resources20_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/20x20"; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/24x24"
	for i in $(dist_resources24_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/24x24"; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/32x32"
	for i in $(dist_resources32_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/32x32"; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/48x48"
	for i in $(dist_resources48_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/48x48"; \
	done
	mkdir -p "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/480x480"
	for i in $(dist_resources480_DATA); \
		do cp -f "$(srcdir)/$$i" "$(top_builddir)/zing-gui.app/Contents/SharedSupport/resources/480x480"; \
	done

	$(MAKE) -C classic mac-copy-resources
	$(MAKE) -C cyril mac-copy-resources
	$(MAKE) -C blukis mac-copy-resources
	$(MAKE) -C default mac-copy-resources
	$(MAKE) -C lone mac-copy-resources
	$(MAKE) -C opencrystal mac-copy-resources
	$(MAKE) -C tango mac-copy-resources
endif

EXTRA_DIST = filezilla.svg

hicolor = $(DESTDIR)$(datadir)/icons/hicolor
icon_sizes = 16x16 32x32 48x48 480x480

install-data-local:
	for size in $(icon_sizes); do \
	  $(MKDIR_P) "$(hicolor)/$$size/apps" || exit 1; \
	  $(INSTALL_DATA) "$(srcdir)/$$size/filezilla.png" "$(hicolor)/$$size/apps/zing-gui.png" || exit 1; \
	done
	$(MKDIR_P) "$(hicolor)/scalable/apps" "$(DESTDIR)$(datadir)/pixmaps"
	$(INSTALL_DATA) "$(srcdir)/filezilla.svg" "$(hicolor)/scalable/apps/zing-gui.svg"
	$(INSTALL_DATA) "$(srcdir)/48x48/filezilla.png" "$(DESTDIR)$(datadir)/pixmaps/zing-gui.png"

uninstall-local:
	for size in $(icon_sizes); do \
	  rm -f "$(hicolor)/$$size/apps/zing-gui.png" || exit 1; \
	done
	rm -f "$(hicolor)/scalable/apps/zing-gui.svg" "$(DESTDIR)$(datadir)/pixmaps/zing-gui.png"
