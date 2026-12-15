# Convenience targets for an out-of-tree CMake build with CMake 3.13 or later.
BUILD_DIR ?= $(CURDIR)/build
GENERATOR ?= Ninja
CMAKE_FLAGS ?=

.PHONY: all configure build test check tags doxydoc gitstats clean
all: build

configure:
	cmake -S src -B "$(BUILD_DIR)" -G "$(GENERATOR)" $(CMAKE_FLAGS)

build: configure
	cmake --build "$(BUILD_DIR)"

test check: build
	cd "$(BUILD_DIR)" && ctest --output-on-failure

tags:
	ctags --c++-kinds=+p --fields=+iaS --extra=+q -R src

doxydoc:
	doxygen

gitstats:
	gitstats . gitstats

clean:
	cmake --build "$(BUILD_DIR)" --target clean
