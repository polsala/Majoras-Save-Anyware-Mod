// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_STORAGE_HPP
#define SA_STORAGE_HPP

#include <array>
#include <filesystem>
#include <vector>

#include "sa_format.h"

namespace sa {
using Bytes = std::vector<uint8_t>;
using Wire = std::array<uint8_t, SA_WIRE_SIZE>;
using Identity = std::array<uint8_t, SA_ID_SIZE>;

enum class Boundary { staged, backup_staged, backup_published, backup_synced, primary_published, primary_synced };
#ifdef SA_STORAGE_TEST
void storage_boundary(Boundary boundary);
#endif

uint32_t crc32(const uint8_t* data, size_t size);
SaStatus inspect(const Bytes& data, const Identity& identity, unsigned slot);
void execute(SaCommand command, const std::filesystem::path& original, Wire& wire, const Bytes& flash = {});
}

#endif
