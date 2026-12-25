CXX      := g++
CXXFLAGS := -O2 -std=c++17
OPENCV   := $(shell pkg-config --cflags --libs opencv4)

all: atmosphere_paint

atmosphere_paint: atmosphere_paint.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ $(OPENCV)

clean:
	rm -f atmosphere_paint
