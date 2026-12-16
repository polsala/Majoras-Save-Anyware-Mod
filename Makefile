# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

BUILD := build
DEPS ?= .deps
GAME ?= $(DEPS)/game
MODTOOL ?= $(DEPS)/tool-build/RecompModTool
MOD_HEADERS := vendor/MMRecompModTemplate/include
NATIVE_HEADERS := vendor/N64Recomp/include
PYTHON ?= python3
MIPS_CC ?= clang-19
MIPS_LD ?= ld.lld-19
SANITIZER_CXX ?= clang++-19
NATIVE_CXX ?= c++
WINDOWS_CXX ?= x86_64-w64-mingw32-g++
MM := $(GAME)/lib/mm-decomp
SYMS := $(GAME)/Zelda64RecompSyms
ABI := abi
MIPS_FLAGS := -target mips -mips2 -mabi=32 -O2 -G0 -mno-abicalls -mno-odd-spreg \
             -mno-check-zero-division -fomit-frame-pointer -fno-builtin -ffunction-sections \
             -nostdinc -D_LANGUAGE_C -DMIPS -DF3DEX_GBI_PL -DGBI_DOWHILE \
             -Wall -Wextra -Werror=section -Wno-unknown-pragmas -Wno-unused-parameter -Wno-incompatible-library-redeclaration
MIPS_INCLUDES := -DSA_PRODUCTION_ABI -Iinclude -Iinclude/sa_abi/sdk -I$(MOD_HEADERS)
REFERENCE_INCLUDES := -Iinclude -I$(BUILD) -I$(MOD_HEADERS) -I$(MOD_HEADERS)/dummy_headers \
                      -I$(MM)/include -I$(MM)/src -idirafter $(MM)/include/libc
MIPS_LINK_FLAGS := -nostdlib -T mod.ld --unresolved-symbols=ignore-all --emit-relocs \
                  -e 0 --no-nmagic -gc-sections
NATIVE_FLAGS := -std=c++20 -O2 -Wall -Wextra -Werror -Iinclude -Inative
SOURCES := $(wildcard src/*.c)
OBJECTS := $(patsubst src/%.c,$(BUILD)/%.o,$(SOURCES))
REFERENCE_BUILD := $(BUILD)/reference-abi
REFERENCE_OBJECTS := $(patsubst src/%.c,$(REFERENCE_BUILD)/%.o,$(SOURCES))

.PHONY: all package windows test sanitize game-probe
all: $(BUILD)/save_anywhere.nrm $(BUILD)/save_anywhere_storage.so

$(BUILD):
	mkdir -p $@

SCENE_TABLE := $(MM)/include/tables/scene_table.h
SCENE_XML := $(MM)/assets/xml/scenes
.PHONY: check-scene-bounds
check-scene-bounds: | $(BUILD)
	$(PYTHON) scripts/entrance_table.py $(MM)/src/code/z_scene_table.c $(SCENE_TABLE) $(SCENE_XML) > $(BUILD)/scene-bounds-check.h
	cmp include/sa_scene_bounds.h $(BUILD)/scene-bounds-check.h

$(BUILD)/%.o: src/%.c Makefile | $(BUILD)
	$(MIPS_CC) $(MIPS_FLAGS) $(MIPS_INCLUDES) -MD -MP -c $< -o $@

.PHONY: check-production-deps
check-production-deps: $(OBJECTS)
	$(PYTHON) scripts/package.py --audit-guest $(BUILD)

$(BUILD)/mod.elf: $(OBJECTS) mod.ld
	$(MIPS_LD) $(OBJECTS) $(MIPS_LINK_FLAGS) -Map $(BUILD)/mod.map -o $@

$(BUILD)/mod.toml: mod.toml $(ABI)/mm.us.rev1.syms.toml $(ABI)/mm.us.rev1.datasyms.toml | $(BUILD)
	sed 's|@SYMS@|$(abspath $(ABI))|g; s|@BUILD@|$(abspath $(BUILD))|g; s|@ICON@|$(abspath $(BUILD)/thumb.png)|g' $< > $@

$(BUILD)/thumb.png: icon.png | $(BUILD)
	cp $< $@

.PHONY: check-reference-symbols
check-reference-symbols: $(BUILD)/mod.elf
	mkdir -p $(BUILD)/abi-check
	$(PYTHON) scripts/reference_symbols.py $< $(SYMS) $(BUILD)/abi-check
	cmp $(ABI)/mm.us.rev1.syms.toml $(BUILD)/abi-check/mm.us.rev1.syms.toml
	cmp $(ABI)/mm.us.rev1.datasyms.toml $(BUILD)/abi-check/mm.us.rev1.datasyms.toml

.PHONY: check-reference-abi
check-reference-abi: $(BUILD)/save_anywhere.nrm
	test "$$(git -C $(MM) rev-parse HEAD)" = "$$(awk '$$1 == "game/lib/mm-decomp" { print $$3 }' scripts/dependencies.lock)"
	git -C $(MM) diff --quiet HEAD -- include src
	mkdir -p $(REFERENCE_BUILD)
	$(MIPS_CC) $(MIPS_FLAGS) $(REFERENCE_INCLUDES) -fsyntax-only tests/guest_abi.c
	set -e; for src in $(SOURCES); do \
	    name=$${src##*/}; \
	    $(MIPS_CC) $(MIPS_FLAGS) $(REFERENCE_INCLUDES) -c "$$src" -o "$(REFERENCE_BUILD)/$${name%.c}.o"; \
	done
	$(MIPS_LD) $(REFERENCE_OBJECTS) $(MIPS_LINK_FLAGS) -Map $(REFERENCE_BUILD)/mod.map -o $(REFERENCE_BUILD)/mod.elf
	sed 's|@SYMS@|$(abspath $(ABI))|g; s|@BUILD@|$(abspath $(REFERENCE_BUILD))|g; s|@ICON@|$(abspath $(BUILD)/thumb.png)|g' mod.toml > $(REFERENCE_BUILD)/mod.toml
	$(MODTOOL) $(REFERENCE_BUILD)/mod.toml $(REFERENCE_BUILD)
	cmp $(BUILD)/mod_binary.bin $(REFERENCE_BUILD)/mod_binary.bin
	cmp $(BUILD)/mod_syms.bin $(REFERENCE_BUILD)/mod_syms.bin

$(BUILD)/game_probe.o $(BUILD)/native_observer.o: $(BUILD)/%.o: tests/%.c | $(BUILD)
	$(MIPS_CC) $(MIPS_FLAGS) $(REFERENCE_INCLUDES) -MMD -MP -c $< -o $@

$(BUILD)/game_probe.elf $(BUILD)/native_observer.elf: $(BUILD)/%.elf: $(BUILD)/%.o mod.ld
	$(MIPS_LD) $< $(MIPS_LINK_FLAGS) -o $@

$(BUILD)/game_probe.toml $(BUILD)/native_observer.toml: $(BUILD)/%.toml: tests/%.toml $(SYMS)/mm.us.rev1.syms.toml $(SYMS)/mm.us.rev1.datasyms.toml | $(BUILD)
	sed 's|@SYMS@|$(abspath $(SYMS))|g; s|@BUILD@|$(abspath $(BUILD))|g' $< > $@

game-probe: $(BUILD)/save_anywhere_game_probe.nrm $(BUILD)/save_anywhere_native_observer.nrm

$(BUILD)/save_anywhere_game_probe.nrm $(BUILD)/save_anywhere_native_observer.nrm: $(BUILD)/save_anywhere_%.nrm: $(BUILD)/%.elf $(BUILD)/%.toml
	mkdir -p $(BUILD)/$*-package
	$(MODTOOL) $(BUILD)/$*.toml $(BUILD)/$*-package
	cp $(BUILD)/$*-package/$(@F) $@

$(BUILD)/save_anywhere.nrm: $(BUILD)/mod.elf $(BUILD)/mod.toml $(BUILD)/thumb.png | check-production-deps
	$(MODTOOL) $(BUILD)/mod.toml $(BUILD)

$(BUILD)/save_anywhere_storage.so: native/bridge.cpp native/storage.cpp native/storage.hpp native/exports.map include/sa_format.h $(NATIVE_HEADERS)/recomp.h | $(BUILD)
	$(NATIVE_CXX) $(NATIVE_FLAGS) -fvisibility=hidden -isystem $(NATIVE_HEADERS) \
	    -fPIC -shared -pthread -Wl,--version-script=native/exports.map native/bridge.cpp native/storage.cpp -o $@

windows: $(BUILD)/save_anywhere_storage.dll

$(BUILD)/save_anywhere_storage.dll: native/bridge.cpp native/storage.cpp native/storage.hpp include/sa_format.h $(NATIVE_HEADERS)/recomp.h | $(BUILD)
	$(WINDOWS_CXX) $(NATIVE_FLAGS) -fvisibility=hidden -isystem $(NATIVE_HEADERS) \
	    -shared -static -pthread -Wl,--no-insert-timestamp,-Map,$(BUILD)/windows.map native/bridge.cpp native/storage.cpp -o $@

$(BUILD)/storage_test: tests/storage_test.cpp native/storage.cpp native/storage.hpp include/sa_format.h | $(BUILD)
	$(NATIVE_CXX) $(NATIVE_FLAGS) -DSA_STORAGE_TEST tests/storage_test.cpp native/storage.cpp -o $@

test: $(BUILD)/storage_test
	$(BUILD)/storage_test

.PHONY: stress
stress: $(BUILD)/storage_test
	$(BUILD)/storage_test --stress

sanitize: | $(BUILD)
	$(SANITIZER_CXX) $(NATIVE_FLAGS) -DSA_STORAGE_TEST -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
	    tests/storage_test.cpp native/storage.cpp -o $(BUILD)/storage_sanitized
	$(BUILD)/storage_sanitized

package:
	$(PYTHON) scripts/package.py --make "$(MAKE)" --deps "$(abspath $(DEPS))" \
	    --mips-cc "$(MIPS_CC)" --mips-ld "$(MIPS_LD)" --native-cxx "$(NATIVE_CXX)" --windows-cxx "$(WINDOWS_CXX)"

-include $(OBJECTS:.o=.d) $(BUILD)/game_probe.d $(BUILD)/native_observer.d

.PHONY: analyze
analyze: | $(BUILD)
	$(SANITIZER_CXX) --analyze -std=c++20 -Iinclude -Inative \
	    -o $(BUILD)/storage-analysis.plist native/storage.cpp
	$(SANITIZER_CXX) --analyze $(NATIVE_FLAGS) -isystem $(NATIVE_HEADERS) \
	    -o $(BUILD)/bridge-analysis.plist native/bridge.cpp

HOST_GAME_FLAGS := -O2 -g -D_LANGUAGE_C -DF3DEX_GBI_PL -DGBI_DOWHILE -ffunction-sections -fdata-sections \
                   -Wno-incompatible-library-redeclaration $(REFERENCE_INCLUDES)

$(BUILD)/test_item_tables.c: scripts/test_item_tables.py $(MM)/src/code/code_8012EC80.c $(MM)/src/code/z_play.c | $(BUILD)
	$(PYTHON) $^ > $@

$(BUILD)/host_scene_table.o: $(MM)/src/code/z_scene_table.c | $(BUILD)
	$(MIPS_CC) $(HOST_GAME_FLAGS) -c $< -o $@

$(BUILD)/checkpoint_test: tests/checkpoint_test.c src/checkpoint.c src/participants.c $(BUILD)/test_item_tables.c \
                          $(BUILD)/host_scene_table.o include/sa_scene_bounds.h include/sa_game.h \
                          include/sa_format.h include/sa_restore.h include/sa_deferred.h include/sa_participant.h
	$(MIPS_CC) $(HOST_GAME_FLAGS) $(filter %.c %.o,$^) -Wl,--gc-sections -o $@

.PHONY: test-game
test-game: $(BUILD)/checkpoint_test
	$(BUILD)/checkpoint_test
	$(BUILD)/checkpoint_test --emit-v1 > $(BUILD)/stationary-v1.payload
	gzip -dc tests/fixtures/stationary-v1.payload.gz | cmp - $(BUILD)/stationary-v1.payload

.PHONY: sanitize-game
sanitize-game: $(BUILD)/checkpoint_test
	$(MIPS_CC) $(HOST_GAME_FLAGS) -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
	    tests/checkpoint_test.c src/checkpoint.c src/participants.c $(BUILD)/test_item_tables.c \
	    $(BUILD)/host_scene_table.o -Wl,--gc-sections -o $(BUILD)/checkpoint_sanitized
	$(BUILD)/checkpoint_sanitized

$(BUILD)/bridge_test: tests/bridge_test.cpp native/bridge.cpp native/storage.cpp native/storage.hpp include/sa_format.h $(NATIVE_HEADERS)/recomp.h | $(BUILD)
	$(NATIVE_CXX) $(NATIVE_FLAGS) -DSA_BRIDGE_TEST -pthread -isystem $(NATIVE_HEADERS) $(filter %.cpp,$^) -ldl -o $@

.PHONY: test-bridge
test-bridge: $(BUILD)/bridge_test $(BUILD)/save_anywhere_storage.so
	$(BUILD)/bridge_test $(abspath $(BUILD)/save_anywhere_storage.so)
