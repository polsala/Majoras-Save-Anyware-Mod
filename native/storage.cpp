// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "storage.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sa {
namespace {
namespace fs = std::filesystem;

constexpr uint8_t magic[] = {'M', 'M', 'S', 'A', 'V', 'E', '\r', '\n'};
enum {
    version = 8, header_size = 10, runtime = 12, mod_version = 16, checksum = 20, game = 24,
    identity_at = 28, slot_at = 57, flags = 58, fidelity = 59, timestamp = 60,
    generation = 68, size_at = 76, scene = 80, room = 82, day = 83, clock_at = 84,
    form = 86, health = 88, label = 92, note = 125, rom_revision = 206, compression = 207,
    deleted_generation = 80
};
constexpr uint8_t tombstone = 2;
constexpr uint8_t locked = 1;

void store64(uint8_t* dst, uint64_t value) {
    sa_put(dst, 4, static_cast<uint32_t>(value >> 32));
    sa_put(dst + 4, 4, static_cast<uint32_t>(value));
}

uint64_t get64(const uint8_t* src) {
    return (uint64_t(sa_get(src, 4)) << 32) | sa_get(src + 4, 4);
}

SaStatus inspect_sections(const uint8_t* payload, size_t remaining, uint8_t fidelity_value, uint8_t* meta = nullptr) {
    const unsigned last = fidelity_value == SA_FIDELITY_LOCOMOTION ? SA_LOCOMOTION_SECTION : 4;
    for (unsigned id = 1; id <= last; ++id) {
        if (remaining < 8 || sa_get(payload, 2) != id) {
            return SA_CORRUPT;
        }
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        const unsigned length = sa_get(payload + 4, 4);
        if (length == 0 || length > remaining - 8 || (id == SA_LOCOMOTION_SECTION && length != SA_LOCOMOTION_SIZE)) {
            return SA_CORRUPT;
        }
        payload += 8 + length;
        remaining -= 8 + length;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_PLAYER_ACTION_SECTION) {
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        if (sa_get(payload + 4, 4) != SA_PLAYER_ACTION_SIZE || remaining < 8 + SA_PLAYER_ACTION_SIZE ||
            (last == SA_LOCOMOTION_SECTION ? payload[8] != SA_PLAYER_MOVE :
             (payload[8] != SA_PLAYER_STAND && payload[8] != SA_PLAYER_TURN))) {
            return SA_CORRUPT;
        }
        if (meta) meta[SA_ACTION] = payload[8];
        payload += 8 + SA_PLAYER_ACTION_SIZE;
        remaining -= 8 + SA_PLAYER_ACTION_SIZE;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_ACTORS_SECTION) {
        const unsigned revision = sa_get(payload + 2, 2);
        if (revision != 1 && revision != SA_ACTORS_REVISION) {
            return SA_INCOMPATIBLE;
        }
        const unsigned length = sa_get(payload + 4, 4);
        if (length > remaining - 8 || !sa_actor_section_size_valid(payload + 8, length, revision)) {
            return SA_CORRUPT;
        }
        if (meta) {
            meta[SA_WORLD] = SA_WORLD_RECORDED | payload[10];
        }
        payload += 8 + length;
        remaining -= 8 + length;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_BOTTLE_SECTION) {
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        if (remaining < 8 + SA_BOTTLE_SECTION_SIZE || sa_get(payload + 4, 4) != SA_BOTTLE_SECTION_SIZE) {
            return SA_CORRUPT;
        }
        payload += 8 + SA_BOTTLE_SECTION_SIZE;
        remaining -= 8 + SA_BOTTLE_SECTION_SIZE;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_PARTICIPANT_SECTION) {
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        const unsigned length = sa_get(payload + 4, 4);
        if (length < 10 || length > 1 + SA_PARTICIPANT_RECORDS_MAX * (8 + SA_PARTICIPANT_RECORD_MAX) ||
            length > remaining - 8) {
            return SA_CORRUPT;
        }
        payload += 8 + length;
        remaining -= 8 + length;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_ENVIRONMENT_SECTION) {
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        if (remaining < 8 + SA_ENVIRONMENT_SECTION_SIZE || sa_get(payload + 4, 4) != SA_ENVIRONMENT_SECTION_SIZE) {
            return SA_CORRUPT;
        }
        if (meta) meta[SA_ENVIRONMENT] = 1;
        payload += 8 + SA_ENVIRONMENT_SECTION_SIZE;
        remaining -= 8 + SA_ENVIRONMENT_SECTION_SIZE;
    }
    if (remaining >= 8 && sa_get(payload, 2) == SA_SUPPORT_SECTION) {
        if (sa_get(payload + 2, 2) != 1) {
            return SA_INCOMPATIBLE;
        }
        if (remaining < 8 + SA_SUPPORT_SECTION_SIZE || sa_get(payload + 4, 4) != SA_SUPPORT_SECTION_SIZE) {
            return SA_CORRUPT;
        }
        payload += 8 + SA_SUPPORT_SECTION_SIZE;
        remaining -= 8 + SA_SUPPORT_SECTION_SIZE;
    }
    if (remaining >= 8) {
        const unsigned id = sa_get(payload, 2);
        if (id > SA_SUPPORT_SECTION && id < 0x8000 && sa_get(payload + 2, 2) != 0 &&
            sa_get(payload + 4, 4) <= remaining - 8) {
            return SA_INCOMPATIBLE;
        }
    }
    return sa_optional_sections_valid(payload, static_cast<unsigned>(remaining)) ? SA_OK : SA_CORRUPT;
}

bool valid_text(const uint8_t* begin, size_t length) {
    const auto* end = begin + length;
    const auto* zero = std::find(begin, end, 0);
    return zero != end && std::all_of(begin, zero, [](uint8_t c) {
        // RecompUI renders labels as markup. Exclude markup delimiters.
        return c >= 32 && c <= 126 && c != '<' && c != '>' && c != '&';
    }) && std::all_of(zero, end, [](uint8_t c) { return c == 0; });
}

#ifdef _WIN32
using Handle = HANDLE;
const Handle invalid = INVALID_HANDLE_VALUE;
#else
using Handle = int;
constexpr Handle invalid = -1;
#endif

class Directory {
public:
    explicit Directory(const fs::path& path)
#ifdef _WIN32
        : path(path)
#endif
    {
#ifdef _WIN32
        open_directory(path.root_path());
        fs::path cursor = path.root_path();
        for (const auto& part : path.relative_path()) {
            cursor /= part;
            open_directory(cursor);
        }
#else
        int root = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (root < 0) {
            throw std::runtime_error("cannot open filesystem root");
        }
        descriptor = root;
        try {
            for (const auto& part : path.relative_path()) {
                descend(part, false);
            }
        } catch (...) {
            close(descriptor);
            throw;
        }
#endif
    }

    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;

    ~Directory() {
#ifndef _WIN32
        close(descriptor);
#endif
    }

    void child(const fs::path& name) {
#ifdef _WIN32
        path /= name;
        if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            throw std::runtime_error("cannot create checkpoint directory");
        }
        open_directory(path);
#else
        descend(name, true);
#endif
    }

    bool sync() const {
#ifdef _WIN32
        // The publish operation uses MOVEFILE_WRITE_THROUGH on this platform.
        return true;
#else
        return fsync(descriptor) == 0;
#endif
    }

#ifdef _WIN32
    fs::path file(const fs::path& name) const { return path / name; }
#else
    int fd() const { return descriptor; }
#endif

private:
#ifdef _WIN32
    struct CloseDirectory {
        void operator()(void* handle) const { CloseHandle(handle); }
    };
    fs::path path;
    std::vector<std::unique_ptr<void, CloseDirectory>> anchors;

    void open_directory(const fs::path& directory) {
        HANDLE handle = CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (handle == invalid) {
            throw std::runtime_error("cannot open checkpoint directory");
        }
        std::unique_ptr<void, CloseDirectory> anchor(handle);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle, &info) || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            throw std::runtime_error("unexpected checkpoint directory attributes");
        }
        anchors.push_back(std::move(anchor));
    }
#else
    int descriptor;

    void descend(const fs::path& name, bool create) {
        if (create && mkdirat(descriptor, name.c_str(), 0700) != 0 && errno != EEXIST) {
            throw std::runtime_error("cannot create checkpoint directory");
        }
        const int child = openat(descriptor, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (child < 0) {
            throw std::runtime_error("cannot open checkpoint directory");
        }
        if (create && !sync()) {
            close(child);
            throw std::runtime_error("cannot synchronize checkpoint parent directory");
        }
        close(descriptor);
        descriptor = child;
    }
#endif
};

class Lock {
public:
    explicit Lock(const Directory& dir) {
#ifdef _WIN32
        handle = CreateFileW(dir.file("transaction.lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        BY_HANDLE_FILE_INFORMATION info{};
        if (handle != invalid && (!GetFileInformationByHandle(handle, &info) || GetFileType(handle) != FILE_TYPE_DISK ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || info.nNumberOfLinks != 1)) {
            CloseHandle(handle);
            handle = invalid;
        }
#else
        handle = openat(dir.fd(), "transaction.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        struct stat info{};
        if (handle != invalid && (fstat(handle, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1 ||
            flock(handle, LOCK_EX | LOCK_NB) != 0)) {
            close(handle);
            handle = invalid;
        }
#endif
    }

    ~Lock() {
        if (handle == invalid) {
            return;
        }
#ifdef _WIN32
        CloseHandle(handle);
#else
        close(handle);
#endif
    }

    explicit operator bool() const { return handle != invalid; }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

private:
    Handle handle;
};

enum class ReadResult { ok, missing, invalid, io };

ReadResult read_file(const Directory& dir, const fs::path& name, Bytes& out, bool only_tombstone = false,
                     size_t exact_size = 0) {
    const size_t minimum = exact_size ? exact_size : static_cast<size_t>(SA_HEADER);
    const size_t maximum = exact_size ? exact_size : static_cast<size_t>(only_tombstone ? SA_HEADER : SA_FILE_MAX);
#ifdef _WIN32
    HANDLE file = CreateFileW(dir.file(name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND ? ReadResult::missing : ReadResult::io;
    }
    LARGE_INTEGER size{};
    BY_HANDLE_FILE_INFORMATION info{};
    DWORD count = 0;
    const bool sized = GetFileInformationByHandle(file, &info) && GetFileSizeEx(file, &size);
    const bool regular = sized && GetFileType(file) == FILE_TYPE_DISK && info.nNumberOfLinks == 1 &&
                         !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
    const bool bounded = regular && size.QuadPart >= static_cast<LONGLONG>(minimum) &&
                         size.QuadPart <= static_cast<LONGLONG>(maximum);
    if (bounded) {
        out.resize(static_cast<size_t>(size.QuadPart));
    }
    const bool read = bounded && ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &count, nullptr);
    CloseHandle(file);
    return !sized ? ReadResult::io : !bounded ? ReadResult::invalid :
           read && count == out.size() ? ReadResult::ok : ReadResult::io;
#else
    const int fd = openat(dir.fd(), name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        return errno == ENOENT ? ReadResult::missing : ReadResult::io;
    }
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1) {
        close(fd);
        return ReadResult::io;
    }
    if (info.st_size < static_cast<off_t>(minimum) || info.st_size > static_cast<off_t>(maximum)) {
        close(fd);
        return ReadResult::invalid;
    }
    FILE* file = fdopen(fd, "rb");
    if (file == nullptr) {
        close(fd);
        return ReadResult::io;
    }
    out.resize(maximum + 1);
    const size_t count = fread(out.data(), 1, out.size(), file);
    const bool failed = ferror(file);
    fclose(file);
    if (failed) {
        return ReadResult::io;
    }
    if (count < minimum || count > maximum) {
        return ReadResult::invalid;
    }
    out.resize(count);
    return ReadResult::ok;
#endif
}

bool stage(const Directory& dir, const fs::path& temp, const Bytes& data) {
#ifdef _WIN32
    const auto path = dir.file(temp);
    if (!DeleteFileW(path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
              written == data.size() && FlushFileBuffers(file);
    ok = CloseHandle(file) && ok;
#else
    if (unlinkat(dir.fd(), temp.c_str(), 0) != 0 && errno != ENOENT) {
        return false;
    }
    const int fd = openat(dir.fd(), temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return false;
    }
    FILE* file = fdopen(fd, "wb");
    if (file == nullptr) {
        close(fd);
        return false;
    }
    bool ok = fwrite(data.data(), 1, data.size(), file) == data.size() &&
              fflush(file) == 0 && fsync(fileno(file)) == 0;
    ok = fclose(file) == 0 && ok;
#endif
    Bytes check;
    return ok && read_file(dir, temp, check, false, data.size()) == ReadResult::ok && check == data;
}

bool replace(const Directory& dir, const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    return MoveFileExW(dir.file(from).c_str(), dir.file(to).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    return renameat(dir.fd(), from.c_str(), dir.fd(), to.c_str()) == 0;
#endif
}

void validate_original(const fs::path& original, const Identity& identity) {
    if (!original.is_absolute() || original.extension() != ".bin" || identity.front() > 1) {
        throw std::invalid_argument("invalid original save identity");
    }
#ifdef _WIN32
    const auto drive = original.root_name().native();
    if (drive.size() != 2 || drive[1] != L':') {
        throw std::invalid_argument("the save profile needs a local drive path");
    }
#endif
    for (const auto& part : original.relative_path()) {
        if (part.empty() || part == "." || part == "..") {
            throw std::invalid_argument("invalid save profile path component");
        }
#ifdef _WIN32
        if (part.native().find(L':') != fs::path::string_type::npos) {
            throw std::invalid_argument("unexpected data stream in save profile path");
        }
#endif
    }
}

void open_slots(Directory& directory, const fs::path& original, const Identity& identity) {
    std::string hex;
    for (uint8_t byte : identity) {
        hex += "0123456789abcdef"[byte >> 4];
        hex += "0123456789abcdef"[byte & 15];
    }
    directory.child("save-anywhere");
    directory.child(original.filename());
    directory.child(hex);
}

fs::path suffix(fs::path path, const char* value) {
    path += value;
    return path;
}

bool absent(const Directory& dir, const fs::path& name) {
#ifdef _WIN32
    return GetFileAttributesW(dir.file(name).c_str()) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    struct stat status{};
    return fstatat(dir.fd(), name.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT;
#endif
}

bool publish_recovery(const Directory& dir, const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    return MoveFileExW(dir.file(from).c_str(), dir.file(to).c_str(), MOVEFILE_WRITE_THROUGH);
#else
    if (linkat(dir.fd(), from.c_str(), dir.fd(), to.c_str(), 0) != 0) {
        return false;
    }
    return unlinkat(dir.fd(), from.c_str(), 0) == 0 && dir.sync();
#endif
}

// Layout from z_sram_NES.c and z64save.h at the pinned revision. For new-cycle
// records the checksum covers Save. Owl saves and autosaves cover the
// SaveContext prefix ending just before fileNum.
bool native_record(const uint8_t* record, const Identity& identity, bool owl) {
    constexpr size_t checksum_offset = 0x100a;
    if (!std::equal(record + 0x24, record + 0x2a, "ZELDA3") ||
        !std::equal(record + 0x2c, record + 0x34, identity.begin() + 1) ||
        !std::equal(record + 0xfec, record + 0x1000, identity.begin() + 9) ||
        (owl ? record[0x23] != 1 && record[0x23] != 2 : record[0x23] != 0)) {
        return false;
    }
    uint32_t sum = 0;
    const size_t size = owl ? 0x3ca0 : 0x100c;
    for (size_t i = 0; i < size; ++i) {
        sum += record[i];
    }
    sum -= record[checksum_offset] + record[checksum_offset + 1];
    return (sum & 0xffff) == sa_get(record + checksum_offset, 2);
}

SaStatus back_up_native(const fs::path& original, const Identity& identity, Wire& wire, const Bytes& flash) {
    if (flash.size() != SA_FLASH_SIZE) {
        return SA_INVALID;
    }
    const auto* cycle = flash.data() + identity.front() * 0x4000;
    const auto* owl = flash.data() + 0x8000 + identity.front() * 0x8000;
    if (!native_record(cycle, identity, false) && !native_record(cycle + 0x2000, identity, false) &&
        !native_record(owl, identity, true) && !native_record(owl + 0x4000, identity, true)) {
        return SA_INCOMPATIBLE;
    }
    Directory directory(original.parent_path());
    const auto filename = original.filename();
    const auto temporary = suffix(filename, ".temp");
    // The guest has closed write admission and captured the authoritative
    // FlashROM buffer. The runtime keeps .temp present through both host copies.
    // A matching primary with no .temp proves the captured image is committed.
    // A queued write of identical bytes cannot change the image we back up.
    Bytes disk;
    bool matched = false;
    for (unsigned attempt = 0; attempt < 20; ++attempt) {
        if (absent(directory, temporary) &&
            read_file(directory, filename, disk, false, SA_FLASH_SIZE) == ReadResult::ok &&
            disk == flash && absent(directory, temporary)) {
            matched = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (!matched) {
        return SA_NATIVE_UNSETTLED;
    }

    directory.child("save-anywhere-native-recovery");
    directory.child(filename);
    Lock lock(directory);
    if (!lock) {
        return SA_IO;
    }
    Bytes record(SA_NATIVE_HEADER + SA_FLASH_SIZE, 0);
    auto* out = record.data();
    std::copy_n("SANATIVE", 8, out);
    sa_put(out + 8, 2, 1);
    sa_put(out + 10, 2, SA_NATIVE_HEADER);
    sa_put(out + 12, 4, SA_RUNTIME);
    sa_put(out + 16, 4, SA_FLASH_SIZE);
    std::copy(identity.begin(), identity.end(), out + 24);
    sa_put(out + 56, 4, sa_get(wire.data() + SA_OPERATION, 4));
    sa_put(out + 60, 4, sa_get(wire.data() + SA_SESSION, 4));
    std::copy_n(wire.data() + SA_GENERATION, 8, out + 64);
    std::random_device random;
    const uint64_t random_id = (uint64_t(random()) << 32) | random();
    const uint64_t id = random_id ? random_id : 1;
    store64(out + 72, id);
    store64(out + 80, std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    std::copy(flash.begin(), flash.end(), out + SA_NATIVE_HEADER);
    sa_put(out + checksum, 4, crc32(out, record.size()));
    const auto name = std::to_string(id) + ".saflash";
    const auto temp = suffix(name, ".tmp");
    if (!stage(directory, temp, record) || !publish_recovery(directory, temp, name)) {
        return SA_IO;
    }
    Bytes check;
    if (read_file(directory, name, check, false, record.size()) != ReadResult::ok || check != record) {
        return SA_IO;
    }
    store64(wire.data() + SA_GENERATION, id);
    return SA_OK;
}

SaStatus checked_read(const Directory& dir, const fs::path& path, const Identity& identity, unsigned slot, Bytes& data, bool only_tombstone = false) {
    switch (read_file(dir, path, data, only_tombstone)) {
        case ReadResult::missing: return SA_EMPTY;
        case ReadResult::invalid: return SA_CORRUPT;
        case ReadResult::io: return SA_IO;
        case ReadResult::ok: return inspect(data, identity, slot);
    }
    return SA_IO;
}

struct Slot {
    Bytes data;
    SaStatus status;
    bool from_backup = false;
    bool backup_available = false;
};

Slot read_slot(const Directory& dir, const fs::path& path, const Identity& identity, unsigned slot, bool list = false) {
    Slot primary{};
    primary.status = checked_read(dir, path, identity, slot, primary.data);
    if (primary.status == SA_INCOMPATIBLE || primary.status == SA_IO ||
        (primary.status == SA_OK && (primary.data[flags] & tombstone))) {
        return primary;
    }
    Slot backup{};
    backup.status = checked_read(dir, suffix(path, ".bak"), identity, slot, backup.data, !list && primary.status == SA_OK);
    backup.from_backup = backup.status == SA_OK;
    if (primary.status == SA_OK) {
        // A delete publishes the backup tombstone first. It supersedes only the record it deleted.
        if (backup.status == SA_OK && (backup.data[flags] & tombstone) &&
            get64(backup.data.data() + deleted_generation) == get64(primary.data.data() + generation)) {
            return backup;
        }
        primary.backup_available = backup.status == SA_OK && !(backup.data[flags] & tombstone);
        return primary;
    }
    if (backup.status == SA_EMPTY && primary.status == SA_CORRUPT) {
        return primary;
    }
    return backup;
}

void export_meta(uint8_t* out, const Slot& slot) {
    std::fill_n(out + SA_SIZE, 4, 0);
    std::fill(out + SA_LABEL, out + SA_NEXT_META, 0);
    SaStatus status = slot.status;
    if (status == SA_OK) {
        const auto* record = slot.data.data();
        std::copy_n(record + generation, 8, out + SA_GENERATION);
        if (record[flags] & tombstone) {
            status = SA_EMPTY;
        } else {
            sa_put(out + SA_SIZE, 4, sa_get(record + size_at, 4));
            std::copy_n(record + label, SA_NAME, out + SA_LABEL);
            std::copy_n(record + note, SA_DESCRIPTION, out + SA_NOTE);
            std::copy_n(record + scene, 7, out + SA_SCENE);
            std::copy_n(record + health, 2, out + SA_HEALTH);
            std::copy_n(record + timestamp, 8, out + SA_STAMP);
            out[SA_LOCKED] = record[flags] & locked;
            out[SA_FIDELITY] = record[fidelity];
            out[SA_BACKUP_USED] = slot.from_backup;
            out[SA_BACKUP_AVAILABLE] = slot.backup_available;
            inspect_sections(record + SA_HEADER, sa_get(record + size_at, 4), record[fidelity], out);
        }
    }
    sa_put(out + SA_STATUS, 4, status);
}

Bytes make_record(const Wire& wire, const Slot& current, const Identity& identity, unsigned slot, SaCommand command) {
    const bool existing = current.status == SA_OK && !(current.data[flags] & tombstone);
    const bool deleting = command == SA_DELETE;
    const unsigned size = deleting ? 0 : command == SA_EDIT
        ? sa_get(current.data.data() + size_at, 4) : sa_get(wire.data() + SA_SIZE, 4);
    Bytes record(SA_HEADER + size, 0);
    auto* out = record.data();
    std::copy(std::begin(magic), std::end(magic), out);
    sa_put(out + version, 2, SA_VERSION);
    sa_put(out + header_size, 2, SA_HEADER);
    sa_put(out + runtime, 4, SA_RUNTIME);
    sa_put(out + mod_version, 4, SA_MOD_VERSION);
    std::copy_n("MMUS", 4, out + game);
    std::copy(identity.begin(), identity.end(), out + identity_at);
    out[slot_at] = static_cast<uint8_t>(slot);
    out[flags] = deleting ? tombstone : command == SA_EDIT ? wire[SA_LOCKED] : 0;
    out[fidelity] = deleting ? 0 : command == SA_EDIT ? current.data[fidelity] : wire[SA_FIDELITY];
    if (!deleting && !out[fidelity]) {
        out[fidelity] = SA_FIDELITY_REBUILT;
    }
    out[rom_revision] = 1;
    sa_put(out + size_at, 4, size);
    const uint64_t now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    store64(out + timestamp, command == SA_EDIT ? get64(current.data.data() + timestamp) : now);
    std::random_device random;
    const uint64_t id = (uint64_t(random()) << 32) | random();
    store64(out + generation, id ? id : 1);

    if (deleting) {
        store64(out + deleted_generation, get64(current.data.data() + generation));
    } else if (command == SA_WRITE) {
        std::copy_n(wire.data() + SA_SCENE, 7, out + scene);
        std::copy_n(wire.data() + SA_HEALTH, 2, out + health);
        std::copy_n(wire.data() + SA_DATA, size, out + SA_HEADER);
        if (existing) {
            std::copy_n(current.data.data() + label, SA_NAME + SA_DESCRIPTION, out + label);
        }
    } else if (command == SA_EDIT) {
        std::copy_n(current.data.data() + scene, 10, out + scene);
        std::copy_n(current.data.data() + SA_HEADER, size, out + SA_HEADER);
        std::copy_n(wire.data() + SA_LABEL, SA_NAME, out + label);
        std::copy_n(wire.data() + SA_NOTE, SA_DESCRIPTION, out + note);
    }
    sa_put(out + checksum, 4, crc32(out, record.size()));
    return record;
}

void reached(Boundary boundary) {
#ifdef SA_STORAGE_TEST
    storage_boundary(boundary);
#else
    (void)boundary;
#endif
}

SaStatus transact(const Directory& dir, const fs::path& path, const Identity& identity, unsigned slot, SaCommand command, Wire& wire) {
    const Slot current = read_slot(dir, path, identity, slot);
    if (command == SA_READ) {
        const uint64_t expected = get64(wire.data() + SA_EXPECTED);
        if (expected && current.status == SA_OK && expected != get64(current.data.data() + generation)) {
            return SA_CHANGED;
        }
        export_meta(wire.data(), current);
        if (sa_get(wire.data() + SA_STATUS, 4) == SA_OK) {
            std::copy(current.data.begin() + SA_HEADER, current.data.end(), wire.data() + SA_DATA);
        }
        return static_cast<SaStatus>(sa_get(wire.data() + SA_STATUS, 4));
    }
    if (current.status != SA_OK && current.status != SA_EMPTY) {
        return current.status;
    }
    const bool has_record = current.status == SA_OK;
    const bool occupied = has_record && !(current.data[flags] & tombstone);
    const uint64_t previous_id = has_record ? get64(current.data.data() + generation) : 0;
    const bool automatic = slot >= SA_QUICK && command == SA_WRITE;
    if (!automatic && get64(wire.data() + SA_EXPECTED) != previous_id) {
        return SA_CHANGED;
    }
    if (occupied && (current.data[flags] & locked) && command != SA_EDIT) {
        return SA_PROTECTED;
    }
    if (!occupied && command != SA_WRITE) {
        return SA_EMPTY;
    }
    if (command == SA_WRITE && (sa_get(wire.data() + SA_SIZE, 4) == 0 ||
                               sa_get(wire.data() + SA_SIZE, 4) > SA_PAYLOAD_MAX)) {
        return SA_INVALID;
    }
    const Bytes data = make_record(wire, current, identity, slot, command);
    const auto temp = suffix(path, ".tmp");
    const auto backup = suffix(path, ".bak");
    const auto backup_temp = suffix(path, ".bak.tmp");
    if (inspect(data, identity, slot) != SA_OK || !stage(dir, temp, data)) {
        return SA_IO;
    }
    reached(Boundary::staged);
    const bool deleting = command == SA_DELETE;
    if (deleting || (has_record && !current.from_backup)) {
        if (!stage(dir, backup_temp, deleting ? data : current.data)) {
            return SA_IO;
        }
        reached(Boundary::backup_staged);
        if (!replace(dir, backup_temp, backup)) {
            return deleting ? SA_COMMIT_UNCERTAIN : SA_IO;
        }
        reached(Boundary::backup_published);
        if (!dir.sync()) {
            return deleting ? SA_COMMIT_UNCERTAIN : SA_IO;
        }
        reached(Boundary::backup_synced);
    }
    if (!replace(dir, temp, path)) {
        return SA_COMMIT_UNCERTAIN;
    }
    reached(Boundary::primary_published);
    if (!dir.sync()) {
        return SA_COMMIT_UNCERTAIN;
    }
    reached(Boundary::primary_synced);
    Bytes committed;
    if (checked_read(dir, path, identity, slot, committed) != SA_OK || committed != data) {
        return SA_COMMIT_UNCERTAIN;
    }
    export_meta(wire.data(), Slot{std::move(committed), SA_OK, false});
    return command == SA_DELETE ? SA_EMPTY : SA_OK;
}
}

uint32_t crc32(const uint8_t* data, size_t size) {
    static constexpr auto table = [] {
        std::array<uint32_t, 256> values{};
        for (unsigned i = 0; i < values.size(); ++i) {
            uint32_t value = i;
            for (unsigned bit = 0; bit < 8; ++bit) {
                value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
            }
            values[i] = value;
        }
        return values;
    }();
    uint32_t crc = 0xffffffff;
    for (size_t i = 0; i < size; ++i) {
        const uint8_t byte = (i >= checksum && i < checksum + 4) ? 0 : data[i];
        crc = (crc >> 8) ^ table[(crc ^ byte) & 0xff];
    }
    return ~crc;
}

SaStatus inspect(const Bytes& data, const Identity& identity, unsigned slot) {
    if (data.size() < SA_HEADER || data.size() > SA_FILE_MAX ||
        !std::equal(std::begin(magic), std::end(magic), data.begin())) {
        return SA_CORRUPT;
    }
    const uint8_t* in = data.data();
    if (sa_get(in + checksum, 4) != crc32(in, data.size())) {
        return SA_CORRUPT;
    }
    if (sa_get(in + version, 2) != SA_VERSION || sa_get(in + runtime, 4) != SA_RUNTIME ||
        in[rom_revision] != 1 || in[compression] != 0) {
        return SA_INCOMPATIBLE;
    }
    if (sa_get(in + header_size, 2) != SA_HEADER || sa_get(in + size_at, 4) != data.size() - SA_HEADER ||
        (in[flags] & ~(locked | tombstone)) ||
        get64(in + generation) == 0 || !valid_text(in + label, SA_NAME) || !valid_text(in + note, SA_DESCRIPTION)) {
        return SA_CORRUPT;
    }
    if (!std::equal(identity.begin(), identity.end(), in + identity_at) || in[slot_at] != slot ||
        !std::equal(in + game, in + game + 4, "MMUS")) {
        return SA_INCOMPATIBLE;
    }
    if (in[flags] & tombstone) {
        return data.size() == SA_HEADER && in[fidelity] == 0 ? SA_OK : SA_CORRUPT;
    }
    if (in[fidelity] != SA_FIDELITY_REBUILT && in[fidelity] != SA_FIDELITY_LOCOMOTION) {
        return SA_INCOMPATIBLE;
    }
    return in[day] <= 3 && in[form] <= 4
        ? inspect_sections(in + SA_HEADER, data.size() - SA_HEADER, in[fidelity]) : SA_CORRUPT;
}

void execute(SaCommand command, const fs::path& original, Wire& wire, const Bytes& flash) {
    const unsigned slot = sa_get(wire.data() + SA_SLOT, 4);
    auto status = SA_IO;
    try {
        Identity identity{};
        std::copy_n(wire.data() + SA_ID, identity.size(), identity.begin());
        validate_original(original, identity);
        if (command == SA_NATIVE_BACKUP) {
            sa_put(wire.data() + SA_STATUS, 4, back_up_native(original, identity, wire, flash));
            return;
        }
        Directory directory(original.parent_path());
        open_slots(directory, original, identity);
        Lock lock(directory);
        if (lock) {
            if (command == SA_LIST) {
                for (unsigned i = 0; i < SA_SLOTS; ++i) {
                    const auto path = std::to_string(i) + ".mmsave";
                    export_meta(wire.data() + SA_NEXT_META * i, read_slot(directory, path, identity, i, true));
                }
                // The first row contains its own status. Overall status is returned separately.
                sa_put(wire.data() + SA_DATA, 4, SA_OK);
                return;
            }
            if (slot < SA_SLOTS && command >= SA_WRITE && command <= SA_DELETE) {
                status = transact(directory, std::to_string(slot) + ".mmsave", identity, slot, command, wire);
            } else {
                status = SA_INVALID;
            }
        }
    } catch (const std::invalid_argument&) {
        status = SA_INVALID;
    } catch (const std::exception&) {
        status = SA_IO;
    }
    sa_put(wire.data() + (command == SA_LIST ? SA_DATA : SA_STATUS), 4, status);
}
}
