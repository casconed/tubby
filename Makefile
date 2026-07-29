# Native build of the DSP, so it can be exercised without hardware.
# Hardware build lives in pod/.

DAISYSP ?= ../DaisyExamples/DaisySP

SRC = test/test_dub_chamber.cpp \
      src/dub_tank.cpp \
      $(DAISYSP)/Source/Filters/svf.cpp \
      $(DAISYSP)/Source/Control/phasor.cpp

# DaisySP's own .cpp files include their headers flat, so the subdirs go on the
# path too - same thing DaisySP's CMakeLists does.
INC = -Isrc -I$(DAISYSP)/Source -I$(DAISYSP)/DaisySP-LGPL/Source \
      -I$(DAISYSP)/Source/Utility -I$(DAISYSP)/Source/Filters \
      -I$(DAISYSP)/Source/Control

.PHONY: test audio clean

test: build/test
	./build/test

# Same checks, plus wavs in build/ to listen to.
audio: build/test
	./build/test --wav

build/test: $(SRC) src/dub_chamber.h src/dub_tank.h
	@mkdir -p build
	$(CXX) -std=c++14 -O2 -Wall -Wextra -Wno-unused-parameter $(INC) $(SRC) -o $@

clean:
	rm -rf build
