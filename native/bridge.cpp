// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>

#include "recomp.h"
#include "storage.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SA_EXPORT __declspec(dllexport)
#else
#define SA_EXPORT __attribute__((visibility("default")))
#endif

namespace {
#if defined(_WIN32) && !defined(SA_BRIDGE_TEST)
struct Work {
    SaCommand command;
    std::filesystem::path original;
    std::unique_ptr<sa::Wire> wire;
    sa::Bytes flash;
    std::atomic<bool> complete{false};
};

struct ThreadStart {
    HMODULE module;
    std::shared_ptr<Work> work;
};

DWORD WINAPI process_job(void* input) {
    HMODULE module;
    {
        std::unique_ptr<ThreadStart> start(static_cast<ThreadStart*>(input));
        module = start->module;
        auto& work = *start->work;
        sa::execute(work.command, work.original, *work.wire, work.flash);
        work.complete.store(true, std::memory_order_release);
    }
    // The last module reference can be dropped here. No destructor waits under the loader lock.
    FreeLibraryAndExitThread(module, 0);
}
#endif

// One lane serializes submissions and responses. A worker owns no guest addresses.
struct Pending {
    uint32_t operation = 0;
    uint32_t session = 0;

#if defined(_WIN32) && !defined(SA_BRIDGE_TEST)
    std::shared_ptr<Work> work;

    bool busy() const { return bool(work); }

    bool start(SaCommand command, std::filesystem::path original, std::unique_ptr<sa::Wire> wire, sa::Bytes flash) {
        auto next = std::make_shared<Work>();
        next->command = command;
        next->original = std::move(original);
        next->wire = std::move(wire);
        next->flash = std::move(flash);
        auto input = std::make_unique<ThreadStart>();
        input->work = next;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                reinterpret_cast<LPCWSTR>(&process_job), &input->module)) {
            return false;
        }
        HANDLE thread = CreateThread(nullptr, 0, process_job, input.get(), 0, nullptr);
        if (!thread) {
            FreeLibrary(input->module);
            return false;
        }
        input.release();
        CloseHandle(thread);
        work = std::move(next);
        return true;
    }

    std::unique_ptr<sa::Wire> take() {
        if (!work->complete.load(std::memory_order_acquire)) {
            return {};
        }
        auto result = std::move(work->wire);
        work.reset();
        return result;
    }
#else
    // POSIX joins an outstanding worker when this future is destroyed during dlclose.
    std::future<std::unique_ptr<sa::Wire>> response;

    bool busy() const { return response.valid(); }

    bool start(SaCommand command, std::filesystem::path original, std::unique_ptr<sa::Wire> wire, sa::Bytes flash) {
        response = std::async(std::launch::async,
            [command, original = std::move(original), wire = std::move(wire), flash = std::move(flash)]() mutable {
                sa::execute(command, original, *wire, flash);
                return std::move(wire);
            });
        return true;
    }

    std::unique_ptr<sa::Wire> take() {
        if (response.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            return response.get();
        }
        return {};
    }
#endif
};
std::mutex lane_mutex;
Pending pending;

// N64ModernRuntime df7e820 maps the first 512 MiB of the 4 GiB reservation read/write.
// recomp.h MEM_B requires canonical sign-extended KSEG0 addresses and XOR-swaps byte lanes.
bool mapped(gpr addr, uint32_t size) {
    constexpr gpr first = 0xffffffff80000000ULL;
    constexpr gpr end = first + 512 * 1024 * 1024;
    return size > 0 && addr >= first && addr <= end - size;
}

std::filesystem::path read_path(uint8_t* rdram, gpr address, unsigned size) {
    std::u8string path;
    path.reserve(size - 1);
    for (unsigned i = 0; i + 1 < size; ++i) {
        const auto byte = static_cast<char8_t>(MEM_BU(i, address));
        if (byte == 0) {
            return {};
        }
        path.push_back(byte);
    }
    if (MEM_BU(size - 1, address) != 0) {
        return {};
    }
    return std::filesystem::path(path);
}

uint32_t read_word(uint8_t* rdram, gpr address, unsigned offset) {
    uint32_t result = 0;
    for (unsigned i = 0; i < 4; ++i) {
        result = (result << 8) | MEM_BU(offset + i, address);
    }
    return result;
}
}

extern "C" {

SA_EXPORT uint32_t recomp_api_version = 1;

SA_EXPORT void save_anywhere_storage(uint8_t* rdram, recomp_context* ctx) {
    const auto command = ctx->r4;
    const gpr path = ctx->r5;
    const gpr address = ctx->r6;
    ctx->r2 = SA_INVALID;
    if (!rdram || !mapped(address, SA_WIRE_SIZE)) {
        return;
    }
    try {
        std::scoped_lock lock(lane_mutex);
        if (read_word(rdram, address, SA_PROTOCOL) != SA_PROTOCOL_MAGIC) {
            return;
        }
        if (command == SA_HANDSHAKE) {
            ctx->r2 = SA_OK;
            return;
        }
        const auto operation = read_word(rdram, address, SA_OPERATION);
        const auto session = read_word(rdram, address, SA_SESSION);
        if (!operation || !session) {
            return;
        }
        if (command == SA_POLL) {
            if (!pending.busy() || pending.operation != operation || pending.session != session) {
                return;
            }
            ctx->r2 = SA_BUSY;
            if (auto wire = pending.take()) {
                for (unsigned i = 0; i < SA_WIRE_SIZE; ++i) {
                    MEM_BU(i, address) = (*wire)[i];
                }
                ctx->r2 = SA_OK;
            }
            return;
        }
        if (pending.busy()) {
            ctx->r2 = SA_BUSY;
            return;
        }
        const unsigned path_size = read_word(rdram, address, SA_PATH_SIZE);
        if ((command != SA_NATIVE_BACKUP && (command < SA_LIST || command > SA_DELETE)) ||
            path_size < 2 || path_size > SA_PATH_MAX ||
            !mapped(path, path_size)) {
            return;
        }
        auto original = read_path(rdram, path, path_size);
        if (original.empty()) {
            return;
        }
        auto wire = std::make_unique<sa::Wire>();
        for (unsigned i = 0; i < SA_WIRE_SIZE; ++i) {
            (*wire)[i] = MEM_BU(i, address);
        }
        sa::Bytes flash;
        if (command == SA_NATIVE_BACKUP) {
            const auto buffer = static_cast<gpr>(static_cast<int64_t>(
                static_cast<int32_t>(sa_get(wire->data() + SA_DATA, 4))));
            if (!mapped(buffer, SA_FLASH_SIZE)) {
                return;
            }
            flash.resize(SA_FLASH_SIZE);
            for (unsigned i = 0; i < SA_FLASH_SIZE; ++i) {
                flash[i] = MEM_BU(i, buffer);
            }
        }
        if (!pending.start(static_cast<SaCommand>(command), std::move(original), std::move(wire), std::move(flash))) {
            ctx->r2 = SA_IO;
            return;
        }
        pending.operation = operation;
        pending.session = session;
        ctx->r2 = SA_OK;
    } catch (const std::exception&) {
        ctx->r2 = SA_IO;
    }
}
}
