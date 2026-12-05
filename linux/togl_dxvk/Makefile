CXX ?= g++
CXXFLAGS = -m32 -O2 -march=pentium4 -mtune=generic -fPIC -fvisibility=hidden -std=c++17 -Wall -Wextra -Wno-unused-parameter -fno-strict-aliasing
LDFLAGS = -m32 -shared -shared-libgcc -Wl,-z,relro,-z,now,-z,nodelete -Wl,-soname,libtogl.so -ldl -lm -lpthread

all: libtogl.so

dxvk_bridge.o: dxvk_bridge.cpp dxvk_bridge.h livesplit_overlay.h
	$(CXX) $(CXXFLAGS) -Idxvk_include -c $< -o $@

livesplit_overlay.o: livesplit_overlay.cpp livesplit_overlay.h
	$(CXX) $(CXXFLAGS) -Idxvk_include -c $< -o $@

togl_dxvk.o: togl_dxvk.cpp dxvk_bridge.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

libtogl.so: togl_dxvk.o dxvk_bridge.o livesplit_overlay.o
	$(CXX) $(LDFLAGS) $^ -o $@

clean:
	rm -f *.o libtogl.so

.PHONY: all clean
