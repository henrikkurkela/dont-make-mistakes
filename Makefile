DEVCpp = C:/Dev-cpp
CXX = $(DEVCpp)/bin/mingw32-g++.exe
LD = $(DEVCpp)/bin/ld.exe
GCC_DIR = $(DEVCpp)/lib/gcc/mingw32/3.4.2
CXXFLAGS = -O2 -Wall -std=c++98
LDLIBS = -lwsock32 -lstdc++ -lmingw32 -lgcc -lmoldname -lmingwex -lmsvcrt -luser32 -lkernel32 -ladvapi32 -lshell32 -lmingw32 -lgcc -lmoldname -lmingwex -lmsvcrt

all: harness.exe

main.o: main.cpp
	$(CXX) $(CXXFLAGS) -c main.cpp -o main.o

harness.exe: main.o
	$(LD) -o harness.exe $(DEVCpp)/lib/crt2.o $(GCC_DIR)/crtbegin.o -L$(GCC_DIR) -L$(DEVCpp)/lib/gcc -L$(DEVCpp)/mingw32/lib -L$(DEVCpp)/lib main.o $(LDLIBS) $(GCC_DIR)/crtend.o

clean:
	del main.o harness.exe
