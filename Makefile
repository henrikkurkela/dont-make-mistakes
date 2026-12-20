MINGW_DIR ?= C:/Dev-cpp
CXX = $(MINGW_DIR)/bin/mingw32-g++.exe
LD = $(MINGW_DIR)/bin/ld.exe
GCC_DIR ?= $(dir $(shell $(CXX) -print-libgcc-file-name))
CXXFLAGS = -O2 -Wall -std=c++98
LDLIBS = -lwsock32 -lstdc++ -lmingw32 -lgcc -lmoldname -lmingwex -lmsvcrt -luser32 -lkernel32 -ladvapi32 -lshell32 -lmingw32 -lgcc -lmoldname -lmingwex -lmsvcrt
GUI_LDFLAGS = --entry WinMainCRTStartup --subsystem windows
GUI_LDLIBS = $(LDLIBS) -lgdi32

.PHONY: all cli gui clean test tests

all: harness.exe harness_gui.exe

cli: harness.exe

gui: harness_gui.exe

main.o: main.cpp harness_core.h
	$(CXX) $(CXXFLAGS) -c main.cpp -o main.o

main_gui.o: main.cpp harness_core.h
	$(CXX) $(CXXFLAGS) -DHARNESS_GUI -c main.cpp -o main_gui.o

gui.o: gui.cpp harness_core.h
	$(CXX) $(CXXFLAGS) -c gui.cpp -o gui.o

harness.exe: main.o
	$(LD) -o harness.exe $(MINGW_DIR)/lib/crt2.o $(GCC_DIR)/crtbegin.o -L$(GCC_DIR) -L$(MINGW_DIR)/lib/gcc -L$(MINGW_DIR)/mingw32/lib -L$(MINGW_DIR)/lib main.o $(LDLIBS) $(GCC_DIR)/crtend.o

harness_gui.exe: main_gui.o gui.o
	$(LD) $(GUI_LDFLAGS) -o harness_gui.exe $(MINGW_DIR)/lib/crt2.o $(GCC_DIR)/crtbegin.o -L$(GCC_DIR) -L$(MINGW_DIR)/lib/gcc -L$(MINGW_DIR)/mingw32/lib -L$(MINGW_DIR)/lib main_gui.o gui.o $(GUI_LDLIBS) $(GCC_DIR)/crtend.o

tests: tests.exe

test: tests.exe
	.\tests.exe

tests.exe: tests/test_main.o
	$(LD) -o tests.exe $(MINGW_DIR)/lib/crt2.o $(GCC_DIR)/crtbegin.o -L$(GCC_DIR) -L$(MINGW_DIR)/lib/gcc -L$(MINGW_DIR)/mingw32/lib -L$(MINGW_DIR)/lib tests/test_main.o $(LDLIBS) $(GCC_DIR)/crtend.o

tests/test_main.o: tests/test_main.cpp main.cpp harness_core.h
	$(CXX) $(CXXFLAGS) -c tests/test_main.cpp -o tests/test_main.o

clean:
	del main.o main_gui.o gui.o harness.exe harness_gui.exe tests.exe tests/test_main.o
