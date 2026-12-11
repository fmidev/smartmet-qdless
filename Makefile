MODULE = qdless
SPEC = smartmet-qdless

REQUIRES = gdal fmt

include $(or $(PREFIX),$(shell smartbuildcfg --prefix))/share/smartmet/devel/makefile.inc

DEFINES = -DUNIX

ifneq ($(wildcard /usr/include/webp13/webp/encode.h),)
  WEBP_CFLAGS = -I/usr/include/webp13
  WEBP_LIBS = -L$(libdir)/webp13 -lwebpdemux -lwebp
else
  WEBP_CFLAGS =
  WEBP_LIBS = -lwebpdemux -lwebp
endif

INCLUDES += \
	-isystem $(includedir)/netcdf-3 \
	-I$(includedir)/smartmet \
	$(WEBP_CFLAGS) \
	-Iinclude

LIBS += $(PREFIX_LDFLAGS) \
	-lncursesw -ltinfo -lpanelw \
	-ljsoncpp \
	-lnetcdf_c++4 -lnetcdf \
	-lsmartmet-grid-files \
	-lsmartmet-calculator \
	-lsmartmet-smarttools \
	-lsmartmet-newbase \
	-lsmartmet-macgyver \
	-lsmartmet-gis \
	-lboost_regex \
	-lboost_program_options \
	-lboost_iostreams \
	-lboost_thread \
	-lboost_filesystem \
	$(REQUIRED_LIBS) \
	-lhdf5 \
	$(WEBP_LIBS) \
	-lbz2 -ljpeg -lpng -lz -lrt \
	-lpthread \
	-ldl

# Compilation directories

vpath %.cpp source main
vpath %.h include
vpath %.o $(objdir)
vpath %.d $(objdir)

# Files to compile

HDRS     = $(patsubst include/%,%,$(wildcard include/*.h))
SRCS     = $(patsubst source/%,%,$(wildcard source/*.cpp))
OBJS     = $(SRCS:%.cpp=%.o)
OBJFILES = $(OBJS:%.o=obj/%.o)
MAINSRC  = qdless.cpp
MAINOBJ  = obj/qdless.o

INCLUDES := -Iinclude $(INCLUDES)

# qdless-gui: GTK window front end for -X (separate binary so qdless itself
# never links GTK). pkg-config is used directly; gtk+-3.0 / pangocairo are
# not in the smartbuild REQUIRES allowlist.
GUI_SRCS   = $(wildcard gui/*.cpp)
GUI_OBJS   = $(GUI_SRCS:gui/%.cpp=obj/gui/%.o)
GUI_CFLAGS = $(shell pkg-config --cflags gtk+-3.0 pangocairo)
GUI_LIBS   = $(shell pkg-config --libs gtk+-3.0 pangocairo) $(REQUIRED_LIBS) -lutil -lrt

ALLSRCS = $(wildcard main/*.cpp source/*.cpp)

.PHONY: test rpm

# Rules

all: objdir qdless qdless-gui
debug: objdir qdless qdless-gui
release: objdir qdless qdless-gui
profile: objdir qdless qdless-gui

qdless: $(MAINOBJ) $(OBJFILES)
	$(CXX) $(LDFLAGS) -o $@ $(MAINOBJ) $(OBJFILES) $(LIBS)

qdless-gui: $(GUI_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $(GUI_OBJS) $(GUI_LIBS)

clean:
	rm -f qdless qdless-gui source/*~ include/*~ main/*~
	rm -rf obj
	@if [ -f test/Makefile ]; then $(MAKE) -C test $@; fi

format:
	clang-format -i -style=file include/*.h source/*.cpp main/*.cpp gui/*.h gui/*.cpp

mandir ?= $(PREFIX)/share/man

install:
	mkdir -p $(bindir)
	$(INSTALL_PROG) qdless $(bindir)/qdless
	$(INSTALL_PROG) qdless-gui $(bindir)/qdless-gui
	mkdir -p $(datadir)/smartmet/qdless/palettes
	$(INSTALL_DATA) cnf/qdless.conf $(datadir)/smartmet/qdless/qdless.conf
	@for f in palettes/*.json; do \
	  echo $(INSTALL_DATA) $$f $(datadir)/smartmet/qdless/palettes/; \
	  $(INSTALL_DATA) $$f $(datadir)/smartmet/qdless/palettes/; \
	done
	$(INSTALL_DATA) data/cities1000.tsv $(datadir)/smartmet/qdless/cities1000.tsv
	$(INSTALL_DATA) data/foot.png $(datadir)/smartmet/qdless/foot.png
	$(INSTALL_DATA) data/transfoot.png $(datadir)/smartmet/qdless/transfoot.png
	@for d in data/muybridge/*/; do \
	  name=$$(basename $$d); \
	  mkdir -p $(datadir)/smartmet/qdless/muybridge/$$name; \
	  for f in $$d*.png; do \
	    $(INSTALL_DATA) $$f $(datadir)/smartmet/qdless/muybridge/$$name/; \
	  done; \
	done
	@for d in data/kenney/*/; do \
	  name=$$(basename $$d); \
	  mkdir -p $(datadir)/smartmet/qdless/kenney/$$name; \
	  for f in $$d*.png; do \
	    $(INSTALL_DATA) $$f $(datadir)/smartmet/qdless/kenney/$$name/; \
	  done; \
	done
	mkdir -p $(datadir)/smartmet/qdless/cmu
	@for f in data/cmu/*.bvh; do \
	  $(INSTALL_DATA) $$f $(datadir)/smartmet/qdless/cmu/; \
	done

test:
	@if [ -f test/Makefile ]; then cd test && $(MAKE) test; \
	else echo "no test/Makefile — skipping"; fi

objdir:
	@mkdir -p $(objdir)

rpm: clean $(SPEC).spec
	rm -f $(SPEC).tar.gz
	tar -czvf $(SPEC).tar.gz --exclude test --exclude-vcs --transform "s,^,$(SPEC)/," *
	rpmbuild -tb $(SPEC).tar.gz
	rm -f $(SPEC).tar.gz

.SUFFIXES: $(SUFFIXES) .cpp

obj/%.o : %.cpp
	$(CXX) $(CFLAGS) $(INCLUDES) -c -MD -MF $(patsubst obj/%.o, obj/%.d, $@) -MT $@ -o $@ $<

obj/gui/%.o : gui/%.cpp
	@mkdir -p obj/gui
	$(CXX) $(CFLAGS) $(INCLUDES) $(GUI_CFLAGS) -Igui -c -MD -MF $(patsubst %.o,%.d,$@) -MT $@ -o $@ $<

-include obj/*.d
-include obj/gui/*.d
