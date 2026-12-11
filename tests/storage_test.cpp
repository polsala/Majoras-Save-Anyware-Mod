// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "storage.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif


namespace fs = std::filesystem;
using namespace sa;

struct TestDirectory {
    fs::path path = fs::temp_directory_path() / ("save-anywhere-test-" + std::to_string(std::random_device{}()));

    TestDirectory() { fs::create_directory(path); }
    ~TestDirectory() { fs::remove_all(path); }
};

#ifdef SA_STORAGE_TEST
static int crash_boundary = -1;
void sa::storage_boundary(Boundary boundary) {
    if (crash_boundary == static_cast<int>(boundary)) {
        std::_Exit(83);
    }
}
#endif

static Wire request(unsigned file, unsigned slot) {
    Wire wire{};
    wire[SA_ID] = static_cast<uint8_t>(file);
    wire[SA_ID + 1] = 'T';
    sa_put(wire.data() + SA_SLOT, 4, slot);
    return wire;
}

static SaStatus run(SaCommand command, const fs::path& path, Wire& wire) {
    execute(command, path, wire);
    return static_cast<SaStatus>(sa_get(wire.data() + (command == SA_LIST ? SA_DATA : SA_STATUS), 4));
}

static void make_save(Wire& wire, uint8_t seed, unsigned length = 16000) {
    sa_put(wire.data() + SA_SIZE, 4, length);
    wire[SA_DAY] = 3;
    wire[SA_FORM] = 4;
    for (unsigned i = 0; i < length; ++i) {
        wire[SA_DATA + i] = static_cast<uint8_t>(seed + i);
    }
    unsigned offset = SA_DATA;
    const unsigned section = length / 4;
    for (unsigned i = 1; i <= 4; ++i) {
        sa_put(wire.data() + offset, 2, i);
        sa_put(wire.data() + offset + 2, 2, 1);
        sa_put(wire.data() + offset + 4, 4, section - 8);
        offset += section;
    }
    wire[SA_DATA + 8] = seed;
}

static void generation(Wire& to, const uint8_t* source) {
    std::copy_n(source + SA_GENERATION, 8, to.data() + SA_EXPECTED);
}

static Bytes read(const fs::path& p) {
    std::ifstream stream(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(stream), {});
}

static void write(const fs::path& p, const Bytes& content) {
    std::ofstream stream(p, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
    assert(stream.good());
}

static void verify_native_recovery(const fs::path& path) {
    Bytes flash(SA_FLASH_SIZE, 0);
    auto first = request(0, SA_QUICK);
    auto second = request(1, SA_QUICK);
    second[SA_ID + 1] = 'U';
    for (auto* wire : {&first, &second}) {
        const unsigned slot = (*wire)[SA_ID];
        auto* cycle = flash.data() + slot * 0x4000;
        std::copy_n("ZELDA3", 6, cycle + 0x24);
        std::copy_n(wire->data() + SA_ID + 1, 8, cycle + 0x2c);
        unsigned sum = 0;
        for (const auto* byte = cycle; byte != cycle + 0x100c; ++byte) {
            sum += *byte;
        }
        sa_put(cycle + 0x100a, 2, sum);
        sa_put(wire->data() + SA_OPERATION, 4, slot + 15);
        sa_put(wire->data() + SA_SESSION, 4, 3);
    }
    write(path, flash);
    const auto folder = path.parent_path() / "save-anywhere-native-recovery" / path.filename();
    const auto backup = [&](Wire& wire) {
        execute(SA_NATIVE_BACKUP, path, wire, flash);
        return sa_get(wire.data() + SA_STATUS, 4);
    };
    auto wrong = request(1, SA_QUICK);
    assert(backup(wrong) == SA_INCOMPATIBLE);
    auto temporary = path;
    temporary += ".temp";
    write(temporary, flash);
    assert(backup(first) == SA_NATIVE_UNSETTLED && !fs::exists(folder));
    assert(fs::remove(temporary));

    auto different = flash;
    different.back() = 1;
    write(path, different);
    assert(backup(first) == SA_NATIVE_UNSETTLED && !fs::exists(folder));
    write(path, flash);
    assert(backup(first) == SA_OK && backup(second) == SA_OK && backup(first) == SA_OK);
    unsigned generations[2] = {};
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (entry.path().extension() != ".saflash") {
            continue;
        }
        const auto record = read(entry.path());
        assert(record.size() == SA_NATIVE_HEADER + SA_FLASH_SIZE &&
               std::equal(flash.begin(), flash.end(), record.begin() + SA_NATIVE_HEADER));
        assert(sa_get(record.data() + 20, 4) == crc32(record.data(), record.size()));
        assert(record[24] < 2 && sa_get(record.data() + 56, 4) == record[24] + 15u);
        assert(sa_get(record.data() + 60, 4) == 3);
        ++generations[record[24]];
    }
    assert(generations[0] == 2 && generations[1] == 1 && read(path) == flash);
}

#ifdef SA_STORAGE_TEST
#ifdef _WIN32
static void run_windows_child(const fs::path& original, const std::wstring& arguments, DWORD status) {
    std::wstring module(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    assert(length && length < module.size());
    module.resize(length);
    std::wstring line = L"\"" + module + L"\" \"" + original.wstring() + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    assert(CreateProcessW(module.c_str(), line.data(), nullptr, nullptr, FALSE, 0,
                          nullptr, nullptr, &startup, &process));
    CloseHandle(process.hThread);
    const auto waited = WaitForSingleObject(process.hProcess, 10000);
    if (waited == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 98);
        WaitForSingleObject(process.hProcess, 1000);
    }
    DWORD outcome = 0;
    assert(waited == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &outcome) && outcome == status);
    CloseHandle(process.hProcess);
}
#else
static void wait_for(pid_t child, int expected) {
    int status;
    assert(child > 0 && waitpid(child, &status, 0) == child);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == expected);
}
#endif

static void verify_crash(SaCommand command, int cut, const fs::path& original) {
    auto observed = request(0, 0);
    const bool published = cut >= static_cast<int>(Boundary::primary_published);
    const bool deleted = command == SA_DELETE && cut >= static_cast<int>(Boundary::backup_published);
    assert(run(SA_READ, original, observed) == (deleted ? SA_EMPTY : SA_OK));
    if (!deleted) {
        assert(observed[SA_DATA + 8] == (published && command == SA_WRITE ? 34 : 33));
        const std::string label(reinterpret_cast<const char*>(observed.data() + SA_LABEL));
        assert(label == (published && command == SA_EDIT ? "Edited" : ""));
    }
    assert(read(original) == Bytes({1, 2, 3}));
}

static void crash_transactions(const fs::path& dir) {
    for (SaCommand command : { SA_WRITE, SA_EDIT, SA_DELETE }) {
        for (int cut = 0; cut <= static_cast<int>(Boundary::primary_synced); ++cut) {
            const auto original = dir / (std::to_string(command) + "-" + std::to_string(cut) + ".bin");
            write(original, {1, 2, 3});
            auto request_wire = request(0, 0);
            make_save(request_wire, 33);
            assert(run(SA_WRITE, original, request_wire) == SA_OK);
#ifdef _WIN32
            const auto operation = std::to_wstring(command) + L" " + std::to_wstring(cut);
            run_windows_child(original, L"crash " + operation, 83);
            run_windows_child(original, L"verify " + operation, 0);
#else
            generation(request_wire, request_wire.data());
            make_save(request_wire, 34);
            std::copy_n("Edited", 7, request_wire.data() + SA_LABEL);
            const pid_t writer = fork();
            assert(writer >= 0);
            if (writer == 0) {
                crash_boundary = cut;
                run(command, original, request_wire);
                std::_Exit(99);
            }
            wait_for(writer, 83);
            const pid_t reader = fork();
            assert(reader >= 0);
            if (reader == 0) {
                verify_crash(command, cut, original);
                std::_Exit(0);
            }
            wait_for(reader, 0);
#endif
        }
    }
}
#endif

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#ifdef SA_STORAGE_TEST
    if (argc == 3 && std::wstring(argv[2]) == L"reject-reparse") {
        auto listing = request(0, 0);
        assert(run(SA_LIST, argv[1], listing) == SA_IO);
        return 0;
    }
    if (argc == 3 && std::wstring(argv[2]) == L"compete") {
        auto competing = request(0, 0);
        make_save(competing, 99);
        assert(run(SA_WRITE, argv[1], competing) == SA_IO);
        return 0;
    }
    if (argc == 5) {
        const fs::path original(argv[1]);
        const auto command = static_cast<SaCommand>(std::stoi(argv[3]));
        const int cut = std::stoi(argv[4]);
        if (std::wstring(argv[2]) == L"verify") {
            verify_crash(command, cut, original);
            return 0;
        }
        assert(std::wstring(argv[2]) == L"crash");
        auto request_wire = request(0, 0);
        assert(run(SA_READ, original, request_wire) == SA_OK);
        generation(request_wire, request_wire.data());
        make_save(request_wire, 34);
        std::copy_n("Edited", 7, request_wire.data() + SA_LABEL);
        crash_boundary = cut;
        run(command, original, request_wire);
        return 99;
    }
#endif
#else
int main(int argc, char**) {
#endif
    TestDirectory test;
    const auto original = test.path / "mm.n64.us.1.0.bin";
    const auto other_profile = test.path / "alternate.bin";
    write(original, {1, 2, 3});
    write(other_profile, {4, 5, 6});

    auto wire = request(0, 0);
    make_save(wire, 12);
    assert(run(SA_WRITE, original, wire) == SA_OK);
    const auto first = wire;
    auto readback = request(0, 0);
    assert(run(SA_READ, original, readback) == SA_OK && readback[SA_DATA + 8] == 12);
    assert(std::equal(readback.begin() + SA_DATA, readback.begin() + SA_DATA + 16000, first.begin() + SA_DATA));
    auto other_file = request(1, 0);
    assert(run(SA_READ, original, other_file) == SA_EMPTY);
    assert(run(SA_READ, other_profile, readback) == SA_EMPTY);

    auto listing = request(0, 0);
    std::fill_n(listing.data() + SA_NEXT_META + SA_GENERATION, 8, 0xff);
    listing[SA_NEXT_META + SA_LABEL] = 'X';
    assert(run(SA_LIST, original, listing) == SA_OK);
    assert(sa_get(listing.data() + SA_NEXT_META + SA_STATUS, 4) == SA_EMPTY);
    assert(sa_get(listing.data() + SA_NEXT_META + SA_GENERATION, 4) == 0);
    assert(listing[SA_NEXT_META + SA_LABEL] == 0);
    generation(wire, listing.data());
    wire[SA_LOCKED] = 1;
    std::copy_n("Town Save", 9, wire.data() + SA_LABEL);
    std::copy_n("Before dawn", 11, wire.data() + SA_NOTE);
    assert(run(SA_EDIT, original, wire) == SA_OK);
    generation(wire, wire.data());
    assert(run(SA_DELETE, original, wire) == SA_PROTECTED);
    make_save(wire, 17);
    assert(run(SA_WRITE, original, wire) == SA_PROTECTED);

    wire[SA_LOCKED] = 0;
    assert(run(SA_EDIT, original, wire) == SA_OK);
    generation(wire, wire.data());
    assert(run(SA_WRITE, original, wire) == SA_OK);
    assert(run(SA_WRITE, original, wire) == SA_CHANGED);
    auto stale_read = request(0, 0);
    generation(stale_read, first.data());
    assert(run(SA_READ, original, stale_read) == SA_CHANGED);
    assert(run(SA_READ, original, readback) == SA_OK && readback[SA_DATA + 8] == 17);
    assert(std::string(reinterpret_cast<char*>(readback.data() + SA_LABEL)) == "Town Save");

    const auto root = test.path / "save-anywhere" / original.filename();
    fs::path primary;
    for (const auto& entry : fs::directory_iterator(root)) {
        const auto candidate = entry.path() / "0.mmsave";
        if (fs::exists(candidate)) {
            primary = candidate;
        }
    }
    assert(!primary.empty());
    const auto baseline = read(primary);
    const auto backup = fs::path(primary.string() + ".bak");
    const auto previous = read(backup);
    assert(baseline.size() == SA_HEADER + 16000 && previous.size() == baseline.size());

    Identity identity{};
    std::copy_n(first.data() + SA_ID, SA_ID_SIZE, identity.data());
    assert(inspect(baseline, identity, 0) == SA_OK);
    assert(inspect(baseline, identity, 1) == SA_INCOMPATIBLE);
    assert(inspect(baseline, Identity{}, 0) == SA_INCOMPATIBLE);
    auto future = baseline;
    future[9]++;
    sa_put(future.data() + 20, 4, crc32(future.data(), future.size()));
    assert(inspect(future, identity, 0) == SA_INCOMPATIBLE);
    auto legacy = baseline;
    sa_put(legacy.data() + 16, 4, 0x000100);
    sa_put(legacy.data() + 20, 4, crc32(legacy.data(), legacy.size()));
    assert(inspect(legacy, identity, 0) == SA_OK);
    auto optional = baseline;
    optional.insert(optional.end(), {0x80, 1, 0, 1, 0, 0, 0, 1, 41});
    sa_put(optional.data() + 76, 4, optional.size() - SA_HEADER);
    sa_put(optional.data() + 20, 4, crc32(optional.data(), optional.size()));
    assert(inspect(optional, identity, 0) == SA_OK);
    optional[baseline.size()] = 0;
    sa_put(optional.data() + 20, 4, crc32(optional.data(), optional.size()));
    assert(inspect(optional, identity, 0) == SA_CORRUPT);
    sa_put(optional.data() + baseline.size(), 2, SA_SUPPORT_SECTION + 1);
    sa_put(optional.data() + 20, 4, crc32(optional.data(), optional.size()));
    assert(inspect(optional, identity, 0) == SA_INCOMPATIBLE);
    auto action = baseline;
    action.insert(action.end(), {0, SA_PLAYER_ACTION_SECTION, 0, 1, 0, 0, 0, SA_PLAYER_ACTION_SIZE});
    action.resize(action.size() + SA_PLAYER_ACTION_SIZE);
    action[baseline.size() + 8] = 1;
    sa_put(action.data() + 76, 4, action.size() - SA_HEADER);
    sa_put(action.data() + 20, 4, crc32(action.data(), action.size()));
    assert(inspect(action, identity, 0) == SA_OK);
    action[baseline.size() + 8] = 2;
    sa_put(action.data() + 20, 4, crc32(action.data(), action.size()));
    assert(inspect(action, identity, 0) == SA_CORRUPT);
    auto malformed_section = baseline;
    sa_put(malformed_section.data() + SA_HEADER + 4, 4, 0xffffffffu);
    sa_put(malformed_section.data() + 20, 4, crc32(malformed_section.data(), malformed_section.size()));
    assert(inspect(malformed_section, identity, 0) == SA_CORRUPT);
    auto actor_membership = baseline;
    actor_membership.insert(actor_membership.end(),
                            {0, SA_ACTORS_SECTION, 0, SA_ACTORS_REVISION, 0, 0, 0, SA_ACTORS_HEADER_SIZE,
                             0, 0, SA_WORLD_IDENTITIES});
    sa_put(actor_membership.data() + 76, 4, actor_membership.size() - SA_HEADER);
    sa_put(actor_membership.data() + 20, 4, crc32(actor_membership.data(), actor_membership.size()));
    assert(inspect(actor_membership, identity, 0) == SA_OK);
    actor_membership[baseline.size() + 3] = 1;
    sa_put(actor_membership.data() + 20, 4, crc32(actor_membership.data(), actor_membership.size()));
    assert(inspect(actor_membership, identity, 0) == SA_CORRUPT);
    actor_membership[baseline.size() + 3] = SA_ACTORS_REVISION + 1;
    sa_put(actor_membership.data() + 20, 4, crc32(actor_membership.data(), actor_membership.size()));
    assert(inspect(actor_membership, identity, 0) == SA_INCOMPATIBLE);
    for (size_t size = 0; size < baseline.size(); ++size) {
        auto truncated = baseline;
        truncated.resize(size);
        assert(inspect(truncated, identity, 0) == SA_CORRUPT);
    }
    std::mt19937 rng(0x4d4d5341);
    for (unsigned i = 0; i < 2048; ++i) {
        auto corrupted = baseline;
        corrupted[rng() % corrupted.size()] ^= static_cast<uint8_t>(1u << (rng() % 8));
        assert(inspect(corrupted, identity, 0) != SA_OK);
    }

    write(fs::path(primary.string() + ".tmp"), {1, 2});
    assert(run(SA_READ, original, readback) == SA_OK && readback[SA_DATA + 8] == 17);
    const auto lockfile = primary.parent_path() / "transaction.lock";
#ifdef _WIN32
    const HANDLE lock = CreateFileW(lockfile.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    assert(lock != INVALID_HANDLE_VALUE);
    assert(run(SA_READ, original, readback) == SA_IO);
#ifdef SA_STORAGE_TEST
    run_windows_child(original, L"compete", 0);
#endif
    assert(CloseHandle(lock));
#else
    const int fd = open(lockfile.c_str(), O_WRONLY);
    assert(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0);
    assert(run(SA_READ, original, readback) == SA_IO);
#ifdef SA_STORAGE_TEST
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        const pid_t competitor = fork();
        assert(competitor >= 0);
        if (competitor == 0) {
            close(fd);
            auto competing = request(0, 0);
            make_save(competing, 99);
            assert(run(SA_WRITE, original, competing) == SA_IO);
            std::_Exit(0);
        }
        wait_for(competitor, 0);
    }
#endif
    close(fd);

    rlimit limit{};
    assert(getrlimit(RLIMIT_FSIZE, &limit) == 0);
    const rlimit small{64, limit.rlim_max};
    const auto signal_handler = std::signal(SIGXFSZ, SIG_IGN);
    assert(setrlimit(RLIMIT_FSIZE, &small) == 0);
    generation(wire, readback.data());
    make_save(wire, 25);
    assert(run(SA_WRITE, original, wire) == SA_IO);
    assert(setrlimit(RLIMIT_FSIZE, &limit) == 0);
    std::signal(SIGXFSZ, signal_handler);
    assert(read(primary) == baseline && read(backup) == previous);
#endif
    write(primary, {0, 1});
    assert(run(SA_READ, original, readback) == SA_OK && readback[SA_DATA + 8] == 12 &&
           readback[SA_BACKUP_USED] == 1);

    generation(wire, readback.data());
    assert(run(SA_DELETE, original, wire) == SA_EMPTY);
    assert(run(SA_READ, original, readback) == SA_EMPTY);
    write(primary, {0});
    assert(run(SA_READ, original, readback) == SA_EMPTY);

#ifdef SA_STORAGE_TEST
    crash_transactions(test.path);
#endif
#if !defined(_WIN32) && defined(SA_STORAGE_TEST)
    const auto fifo = primary.parent_path() / "2.mmsave";
    assert(mkfifo(fifo.c_str(), 0600) == 0);
    auto special = request(0, 2);
    assert(run(SA_READ, original, special) == SA_IO);
    assert(fs::remove(fifo));
    fs::create_symlink(original, fifo);
    assert(run(SA_WRITE, original, special) == SA_IO);
    assert(fs::remove(fifo));
    fs::create_hard_link(original, fifo);
    assert(run(SA_READ, original, special) == SA_IO);
    assert(fs::remove(fifo));
    fs::create_directory_symlink(test.path, test.path / "linked");
    assert(run(SA_LIST, test.path / "linked" / original.filename(), special) == SA_IO);
#endif
    verify_native_recovery(test.path / "native.bin");
    const unsigned cycles = argc > 1 ? 10000 : 250;
    const auto start = std::chrono::steady_clock::now();
    std::vector<double> samples;
    samples.reserve(cycles);
    for (unsigned i = 0; i < cycles; ++i) {
        const auto iteration_start = std::chrono::steady_clock::now();
        auto quick = request(0, SA_QUICK);
        make_save(quick, static_cast<uint8_t>(i));
        assert(run(SA_WRITE, original, quick) == SA_OK);
        auto load = request(0, SA_QUICK);
        assert(run(SA_READ, original, load) == SA_OK && load[SA_DATA + 8] == static_cast<uint8_t>(i));
        samples.push_back(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - iteration_start).count());
    }
    const auto milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    assert(read(original) == Bytes({1, 2, 3}) && read(other_profile) == Bytes({4, 5, 6}));
    std::sort(samples.begin(), samples.end());
    std::cout << "Storage tests passed. " << cycles << " write/read pairs in " << milliseconds.count()
              << " ms. Pair latency in ms, median " << samples[cycles / 2] << ", p95 " << samples[cycles * 95 / 100]
              << ", p99 " << samples[cycles * 99 / 100] << ", max " << samples.back() << ". Record 16208 bytes.\n";
    return 0;
}
