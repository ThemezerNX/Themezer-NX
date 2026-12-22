# The app built for a computer with SDL2, to look at the UI without a Switch: make -C desktop, then
# ./desktop/themezer-nx-desktop from themezer-nx/ (where romfs: is). Needs SDL2, SDL2_image, SDL2_ttf and curl.

# make -C desktop asan: the same with AddressSanitizer and UndefinedBehaviorSanitizer, as themezer-nx-desktop-asan.
BUILD ?= build
TARGET ?= themezer-nx-desktop
SANITIZE ?=

SOURCES := $(wildcard ../source/*.cpp ../source/*/*.cpp)
C_SOURCES := $(wildcard ../source/libs/*.c)
OBJECTS := $(patsubst ../source/%,$(BUILD)/%,$(SOURCES:.cpp=.o)) $(patsubst ../source/%,$(BUILD)/%,$(C_SOURCES:.c=.o)) \
           $(BUILD)/desktop/switch.o

SDL_CFLAGS := -I/opt/homebrew/include -I/opt/homebrew/include/SDL2
SDL_LIBS := -L/opt/homebrew/lib -lSDL2 -lSDL2_image -lSDL2_ttf
APP_VERSION ?= 4.0.3-dev+desktop
FLAGS := -g -O1 $(SANITIZE) -MMD -MP -Iinclude -I../source $(SDL_CFLAGS) -DAPP_VERSION=\"$(APP_VERSION)\" -DTZ_DESKTOP -include hooks.h

$(TARGET): $(OBJECTS)
	$(CXX) $(SANITIZE) -o $@ $^ $(SDL_LIBS) -lcurl -lz

$(BUILD)/%.o: ../source/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 $(FLAGS) -c $< -o $@

$(BUILD)/%.o: ../source/%.c
	@mkdir -p $(dir $@)
	$(CC) $(FLAGS) -c $< -o $@

$(BUILD)/desktop/switch.o: switch.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 $(FLAGS) -c $< -o $@

-include $(OBJECTS:.o=.d)

asan:
	$(MAKE) BUILD=build-asan TARGET=themezer-nx-desktop-asan \
	    SANITIZE="-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined"

clean:
	rm -rf build build-asan themezer-nx-desktop themezer-nx-desktop-asan

# the tests run with AddressSanitizer and UndefinedBehaviorSanitizer; then the translations are checked (tools/i18n.py)
TEST_SANITIZE := -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined
STRINGS := ../source/core/strings.cpp ../source/core/plural.cpp build/tests/cJSON.o

test: build/tests/archive_test build/tests/thumbhash_test build/tests/version_test build/tests/names_test \
      build/tests/outdated_test build/tests/report_test build/tests/certificates_test build/tests/session_test \
      build/tests/updates_test build/tests/autopilot_test build/tests/strings_test build/tests/files_test \
      build/tests/heap_test build/tests/pack_test
	./build/tests/archive_test
	./build/tests/thumbhash_test
	./build/tests/version_test
	./build/tests/names_test
	./build/tests/outdated_test
	./build/tests/report_test
	./build/tests/certificates_test
	./build/tests/session_test
	./build/tests/updates_test
	./build/tests/autopilot_test
	./build/tests/strings_test
	./build/tests/files_test
	./build/tests/heap_test
	./build/tests/pack_test
	python3 ../../tools/i18n.py check

build/tests/cJSON.o: ../source/libs/cJSON.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -g -O1 $(TEST_SANITIZE) -c $< -o $@

build/tests/strings_test: tests/strings_test.cpp $(STRINGS)
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source $^ -o $@

build/tests/archive_test: tests/archive_test.cpp ../source/core/archive.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@ -lz

build/tests/thumbhash_test: tests/thumbhash_test.cpp ../source/libs/thumbhash.c
	@mkdir -p $(dir $@)
	$(CC) -std=gnu11 -g -O1 $(TEST_SANITIZE) -c ../source/libs/thumbhash.c -o build/tests/thumbhash.o
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source tests/thumbhash_test.cpp build/tests/thumbhash.o -o $@

build/tests/version_test: tests/version_test.cpp ../source/core/version.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@

build/tests/names_test: tests/names_test.cpp ../source/domain/names.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@

build/tests/outdated_test: tests/outdated_test.cpp ../source/domain/outdated.cpp ../source/domain/names.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@

build/tests/report_test: tests/report_test.cpp ../source/domain/report.cpp $(STRINGS)
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source $^ -o $@

build/tests/certificates_test: tests/certificates_test.cpp ../source/core/certificates.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@

build/tests/heap_test: tests/heap_test.cpp ../source/sys/heap.hpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $< -o $@

build/tests/session_test: tests/session_test.cpp ../source/domain/session.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -I../source $^ -o $@

# item_updates and migrate with the API, the workers and the scan faked by the test; sd.h maps /Themes to its folder
build/tests/updates_test: tests/updates_test.cpp ../source/services/item_updates.cpp ../source/services/migrate.cpp \
                          ../source/domain/outdated.cpp ../source/domain/names.cpp $(STRINGS)
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source $(SDL_CFLAGS) -DTZ_DESKTOP -include tests/sd.h $^ -o $@

# the autopilot's script parser, built as development builds build it
build/tests/autopilot_test: tests/autopilot_test.cpp ../source/domain/autopilot_script.cpp
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source -DTZ_DEVTOOLS $^ -o $@

# replace, files::write, installs, the installed record and the settings, on an SD card in a folder of the test's (sd.h)
build/tests/files_test: tests/files_test.cpp ../source/services/themezer.cpp ../source/services/updates.cpp \
                        ../source/services/item_updates.cpp ../source/sys/files.cpp ../source/app/config.cpp \
                        ../source/domain/installs.cpp ../source/domain/installed.cpp ../source/domain/names.cpp \
                        ../source/domain/outdated.cpp ../source/core/version.cpp $(STRINGS)
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source $(SDL_CFLAGS) -DTZ_DESKTOP -DAPP_VERSION=\"4.0.3-dev+test\" \
	    -include tests/sd.h $^ -o $@ -lz

# Exercise the pack worker and the real SD scan without linking the desktop renderer.
build/tests/pack_test: tests/pack_test.cpp ../source/services/item_updates.cpp ../source/services/local.cpp ../source/domain/library.cpp ../source/core/archive.cpp \
                       ../source/services/themezer.cpp ../source/services/updates.cpp ../source/sys/files.cpp \
                       ../source/domain/installs.cpp ../source/domain/names.cpp ../source/domain/outdated.cpp \
                       ../source/core/version.cpp $(STRINGS)
	@mkdir -p $(dir $@)
	$(CXX) -std=c++23 -g -O1 $(TEST_SANITIZE) -Iinclude -I../source $(SDL_CFLAGS) -DTZ_DESKTOP -DTZ_NO_PREVIEWS -DAPP_VERSION=\"4.0.3-dev+test\" \
	    -include tests/sd.h $^ -o $@ -lz
