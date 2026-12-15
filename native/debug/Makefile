OUT ?= ../../build/host
SCENE := ../../fixtures/two_screens
CXXFLAGS ?= -O2
SOURCES := main.cpp protocol.cpp $(SCENE)/scene.cpp

$(OUT)/two-screens: $(SOURCES) protocol.hpp $(SCENE)/scene.hpp Makefile
	mkdir -p "$(OUT)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -Wall -Wextra -Wpedantic -Werror -I. -I$(SCENE) $(SOURCES) $(LDFLAGS) -o "$@"
