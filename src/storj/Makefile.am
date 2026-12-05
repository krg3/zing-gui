bin_PROGRAMS = zing-gui-storj

zing_gui_storj_SOURCES = \
		fzstorj.cpp

zing_gui_storj_LDADD = $(LIBFILEZILLA_LIBS) $(LIBUPLINK_LIBS)

zing_gui_storj_CPPFLAGS = $(LIBFILEZILLA_CFLAGS) $(LIBUPLINK_CFLAGS)

noinst_HEADERS = events.hpp

if MACAPPBUNDLE
noinst_DATA = $(top_builddir)/zing-gui.app/Contents/MacOS/zing-gui-storj$(EXEEXT)
endif

$(top_builddir)/zing-gui.app/Contents/MacOS/zing-gui-storj$(EXEEXT): zing-gui-storj
	mkdir -p $(top_builddir)/zing-gui.app/Contents/MacOS
	cp -f zing-gui-storj $(top_builddir)/zing-gui.app/Contents/MacOS/zing-gui-storj
