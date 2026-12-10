// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "recomp.h"
#include "sa_format.h"

#include <cassert>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
extern "C" void save_anywhere_storage(uint8_t* rdram, recomp_context* ctx);
#endif

using StorageEntry = void (*)(uint8_t*, recomp_context*);

static constexpr gpr base = 0xffffffff80000000ULL;

struct Guest {
    StorageEntry storage;
    std::vector<uint8_t> ram = std::vector<uint8_t>(256 * 1024);

    void byte(gpr address, uint8_t value) {
        ram.at((address ^ 3) - base) = value;
    }

    unsigned word(gpr address) {
        unsigned value = 0;
        for (unsigned i = 0; i < 4; ++i) {
            value = (value << 8) | ram.at(((address + i) ^ 3) - base);
        }
        return value;
    }

    void word(gpr address, uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) {
            byte(address + i, value >> (24 - 8 * i));
        }
    }

    SaStatus call(gpr command, gpr path, gpr wire) {
        recomp_context context{};
        context.r4 = command;
        context.r5 = path;
        context.r6 = wire;
        storage(ram.data(), &context);
        return static_cast<SaStatus>(context.r2);
    }
};

namespace fs = std::filesystem;

static void check_bridge(StorageEntry storage, const fs::path& temp) {
    const auto original = temp / u8"caf\u00e9-\u96ea.bin";
    std::ofstream(original) << "original data";
    const auto path_text = original.u8string();
    Guest guest{storage};
    const gpr path = base + 13;
    const gpr wire = base + 8193;
    const gpr other = base + 65539;
    for (size_t i = 0; i < path_text.size(); ++i) {
        guest.byte(path + i, path_text[i]);
    }
    guest.word(wire + SA_PATH_SIZE, path_text.size() + 1);
    guest.word(wire + SA_OPERATION, 42);
    guest.word(wire + SA_SESSION, 7);
    guest.byte(wire + SA_ID + 1, 'T');
    assert(guest.call(SA_LIST, path, wire) == SA_INVALID);
    guest.word(wire + SA_PROTOCOL, SA_PROTOCOL_MAGIC);
    assert(guest.call(SA_HANDSHAKE, 0, wire) == SA_OK);
    assert(guest.call(SA_LIST, path, 0x80000000) == SA_INVALID);
    assert(guest.call(SA_LIST, path, 0xffffffffa0000000ULL - SA_WIRE_SIZE + 1) == SA_INVALID);
    assert(guest.call(SA_LIST, 0xffffffff9fffffffULL, wire) == SA_INVALID);
    assert(guest.call(0x100000001ULL, path, wire) == SA_INVALID);
    guest.byte(path + path_text.size(), 'X');
    assert(guest.call(SA_LIST, path, wire) == SA_INVALID);
    guest.byte(path + path_text.size(), 0);
    assert(guest.call(SA_LIST, path, wire) == SA_OK);
    guest.byte(path, 0);
    guest.word(other + SA_OPERATION, 42);
    guest.word(other + SA_SESSION, 8);
    guest.word(other + SA_PROTOCOL, SA_PROTOCOL_MAGIC);
    std::thread competing([&] {
        assert(guest.call(SA_LIST, path, other) == SA_BUSY);
        assert(guest.call(SA_POLL, 0, other) == SA_INVALID);
    });
    competing.join();
    const auto stop = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    SaStatus response;
    do {
        response = guest.call(SA_POLL, 0, wire);
        if (response == SA_BUSY) std::this_thread::yield();
    } while (response == SA_BUSY && std::chrono::steady_clock::now() < stop);
    assert(response == SA_OK);
    assert(guest.word(wire + SA_DATA) == SA_OK && guest.word(wire + SA_STATUS) == SA_EMPTY);
    assert(guest.word(wire + SA_OPERATION) == 42 && guest.word(wire + SA_SESSION) == 7);
    assert(guest.call(SA_POLL, 0, wire) == SA_INVALID);
    assert(fs::exists(temp / "save-anywhere" / original.filename()));
}

static void begin_unpolled_request(StorageEntry storage, const fs::path& original) {
    Guest guest{storage};
    const auto text = original.u8string();
    const gpr path = base + 13;
    const gpr wire = base + 8193;
    for (size_t i = 0; i < text.size(); ++i) guest.byte(path + i, text[i]);
    guest.word(wire + SA_PATH_SIZE, text.size() + 1);
    guest.word(wire + SA_PROTOCOL, SA_PROTOCOL_MAGIC);
    guest.word(wire + SA_OPERATION, 43);
    guest.word(wire + SA_SESSION, 7);
    guest.byte(wire + SA_ID + 1, 'T');
    assert(guest.call(SA_LIST, path, wire) == SA_OK);
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    const auto temp = fs::temp_directory_path() / ("sa-bridge-" + std::to_string(std::random_device{}()));
    assert(fs::create_directory(temp));
    const auto profile = temp / "unload.bin";
#ifdef _WIN32
    assert(argc == 2);
    const auto library_path = fs::absolute(argv[1]);
    HMODULE library = LoadLibraryExW(library_path.c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    assert(library);
    const auto* version = std::bit_cast<const uint32_t*>(GetProcAddress(library, "recomp_api_version"));
    const auto storage = std::bit_cast<StorageEntry>(GetProcAddress(library, "save_anywhere_storage"));
    assert(version && *version == 1 && storage);
    check_bridge(storage, temp);
    begin_unpolled_request(storage, profile);
    assert(FreeLibrary(library));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (GetModuleHandleW(library_path.filename().c_str()) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(!GetModuleHandleW(library_path.filename().c_str()));
    assert(fs::exists(temp / "save-anywhere" / profile.filename()));
#else
    check_bridge(save_anywhere_storage, temp);
    if (argc == 2) {
        void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        assert(library);
        const auto* version = static_cast<const uint32_t*>(dlsym(library, "recomp_api_version"));
        assert(version && *version == 1);
        const auto storage = reinterpret_cast<StorageEntry>(dlsym(library, "save_anywhere_storage"));
        assert(storage);
        begin_unpolled_request(storage, profile);
        assert(dlclose(library) == 0);
        assert(fs::exists(temp / "save-anywhere" / profile.filename()));
    }
#endif
    fs::remove_all(temp);
    return 0;
}
