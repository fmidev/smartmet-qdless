# Unit tests for the qdless-gui terminal emulator core (gui/*.cpp without GTK)
# plus the headless end-to-end snapshot script.

REQUIRES = fmt

include $(or $(PREFIX),$(shell smartbuildcfg --prefix))/share/smartmet/devel/makefile.inc

PROG = $(patsubst %.cpp,%,$(wildcard *Test.cpp))

CFLAGS = -DUNIX -D_REENTRANT -O0 -g $(FLAGS)

INCLUDES += -I../gui -I../include

# GUI core sources that need neither GTK nor Pango
CORE_SRCS = $(filter-out ../gui/main.cpp ../gui/GtkView.cpp ../gui/ScreenPainter.cpp ../gui/GdkKeys.cpp, \
                         $(wildcard ../gui/*.cpp))
CORE_OBJS = $(patsubst ../gui/%.cpp,obj/%.o,$(CORE_SRCS))

LIBS += $(PREFIX_LDFLAGS) $(REQUIRED_LIBS) -lutil -lrt -lpthread

all: $(PROG)

clean:
	rm -rf $(PROG) *.o obj

test: $(PROG)
	@rc=0; for prog in $(PROG); do \
	  echo "=== $$prog"; ./$$prog --log_level=message || rc=1; \
	done; \
	if [ -x gui-snapshot.sh ] && [ -x ../qdless-gui ] && [ -x ../qdless ]; then ./gui-snapshot.sh || rc=1; \
	else echo "qdless-gui not built — skipping gui-snapshot.sh"; fi; \
	exit $$rc

obj/%.o: ../gui/%.cpp
	@mkdir -p obj
	$(CXX) $(CFLAGS) $(INCLUDES) -c -MD -MF $(@:.o=.d) -o $@ $<

GTK_CFLAGS = $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS = $(shell pkg-config --libs gtk+-3.0)

obj/GdkKeys.o: ../gui/GdkKeys.cpp
	@mkdir -p obj
	$(CXX) $(CFLAGS) $(INCLUDES) $(GTK_CFLAGS) -c -MD -MF $(@:.o=.d) -o $@ $<

GdkKeysTest: GdkKeysTest.cpp obj/GdkKeys.o $(CORE_OBJS)
	$(CXX) $(CFLAGS) $(INCLUDES) $(GTK_CFLAGS) -o $@ $@.cpp obj/GdkKeys.o $(CORE_OBJS) $(LIBS) $(GTK_LIBS)

$(filter-out GdkKeysTest,$(PROG)): % : %.cpp $(CORE_OBJS)
	$(CXX) $(CFLAGS) $(INCLUDES) -o $@ $@.cpp $(CORE_OBJS) $(LIBS)

-include obj/*.d
