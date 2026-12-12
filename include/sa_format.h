// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_FORMAT_H
#define SA_FORMAT_H

#ifdef MIPS
typedef unsigned char sa_u8;
typedef unsigned int sa_u32;
#else
#include <stdint.h>
typedef uint8_t sa_u8;
typedef uint32_t sa_u32;
#endif

enum {
    SA_VERSION = 1,
    SA_FIDELITY_REBUILT = 1,
    SA_FIDELITY_LOCOMOTION = 2,
    SA_LOCOMOTION_SECTION = 5,
    SA_LOCOMOTION_SIZE = 32,
    SA_PLAYER_ACTION_SECTION = 6,
    SA_PLAYER_ACTION_SIZE = 1,
    SA_PLAYER_LEGACY = 0,
    SA_PLAYER_STAND = 1,
    SA_PLAYER_MOVE = 2,
    SA_PLAYER_TURN = 3,
    SA_ACTORS_SECTION = 7,
    SA_ACTORS_REVISION = 2,
    SA_ACTOR_CAPACITY = 144,
    SA_ACTORS_HEADER_SIZE = 3,
    SA_ACTOR_RECORD_SIZE = 32,
    SA_BOTTLE_SECTION = 8,
    SA_BOTTLE_SECTION_SIZE = 12,
    SA_PARTICIPANT_SECTION = 9,
    SA_PARTICIPANT_RECORDS_MAX = 4,
    SA_PARTICIPANT_RECORD_MAX = 64,
    SA_ENVIRONMENT_SECTION = 10,
    SA_ENVIRONMENT_SECTION_SIZE = 7,
    SA_SUPPORT_SECTION = 11,
    SA_SUPPORT_SECTION_SIZE = 2,
    SA_WORLD_PUZZLES_REBUILD = 1,
    SA_WORLD_COMBAT_REBUILD = 2,
    SA_WORLD_NPCS_REBUILD = 4,
    SA_WORLD_OTHER_REBUILD = 8,
    SA_WORLD_REBUILD_MASK = 15,
    SA_WORLD_ROOM_CLEARED = 16,
    SA_WORLD_IDENTITIES = 32,
    SA_WORLD_FLAGS_MASK = SA_WORLD_REBUILD_MASK | SA_WORLD_ROOM_CLEARED | SA_WORLD_IDENTITIES,
    SA_WORLD_RECORDED = 128,
    SA_RUNTIME = 0x010202,
    SA_MOD_VERSION = 0x000101,
    SA_MANUAL = 4,
    SA_QUICK = 4,
    SA_AUTO = 5,
    SA_SLOTS = 8,
    SA_ID_SIZE = 29,
    SA_NAME = 33,
    SA_DESCRIPTION = 81,
    SA_PAYLOAD_MAX = 24576,
    SA_HEADER = 208,
    SA_FILE_MAX = SA_HEADER + SA_PAYLOAD_MAX,
    SA_STATUS = 0,
    SA_SIZE = 4,
    SA_SLOT = 8,
    SA_EXPECTED = 12,
    SA_ID = 20,
    SA_LABEL = 52,
    SA_NOTE = 85,
    SA_LOCKED = 166,
    SA_SCENE = 168,
    SA_ROOM = 170,
    SA_DAY = 171,
    SA_CLOCK = 172,
    SA_FORM = 174,
    SA_HEALTH = 176,
    SA_STAMP = 180,
    SA_GENERATION = 188,
    SA_FIDELITY = 196,
    SA_BACKUP_USED = 197,
    SA_BACKUP_AVAILABLE = 198,
    SA_WORLD = 199,
    SA_ACTION = 200,
    SA_ENVIRONMENT = 201,
    SA_NEXT_META = 208,
    SA_DATA = SA_NEXT_META * SA_SLOTS,
    SA_OPERATION = SA_DATA + SA_PAYLOAD_MAX,
    SA_SESSION = SA_OPERATION + 4,
    SA_PATH_SIZE = SA_SESSION + 4,
    SA_PROTOCOL = SA_PATH_SIZE + 4,
    SA_PROTOCOL_MAGIC = 0x53415735,
    SA_PATH_MAX = 4096,
    SA_FLASH_SIZE = 0x20000,
    SA_NATIVE_HEADER = 208,
    SA_WIRE_SIZE = SA_PROTOCOL + 4
};

typedef enum SaCommand {
    SA_POLL, SA_LIST, SA_WRITE, SA_READ, SA_EDIT, SA_DELETE, SA_HANDSHAKE, SA_NATIVE_BACKUP
} SaCommand;
typedef enum SaStatus {
    SA_OK = 1, SA_BUSY, SA_EMPTY, SA_CORRUPT, SA_INCOMPATIBLE, SA_PROTECTED,
    SA_CHANGED, SA_IO, SA_INVALID, SA_COMMIT_UNCERTAIN, SA_NATIVE_UNSETTLED
} SaStatus;

static inline sa_u32 sa_get(const sa_u8* src, unsigned width) {
    sa_u32 result = 0;
    for (unsigned i = 0; i < width; ++i) {
        result = (result << 8) | src[i];
    }
    return result;
}

static inline void sa_put(sa_u8* dst, unsigned width, sa_u32 value) {
    while (width != 0) {
        dst[--width] = (sa_u8)value;
        value >>= 8;
    }
}

static inline int sa_actor_section_size_valid(const sa_u8* data, unsigned size, unsigned revision) {
    if (size < SA_ACTORS_HEADER_SIZE || (data[2] & ~SA_WORLD_FLAGS_MASK) ||
        ((data[2] & SA_WORLD_IDENTITIES) != 0) != (revision == SA_ACTORS_REVISION)) {
        return 0;
    }
    const unsigned count = sa_get(data, 2);
    return count <= SA_ACTOR_CAPACITY && size == SA_ACTORS_HEADER_SIZE + count * SA_ACTOR_RECORD_SIZE;
}

/* Optional extension IDs are strictly increasing. Unknown mandatory data requires a new reader. */
static inline int sa_optional_sections_valid(const sa_u8* data, unsigned size) {
    unsigned previous = 0x7fff;
    while (size != 0) {
        if (size < 8) {
            return 0;
        }
        const unsigned id = sa_get(data, 2);
        const unsigned revision = sa_get(data + 2, 2);
        const unsigned length = sa_get(data + 4, 4);
        if (id <= previous || revision == 0 || length > size - 8) {
            return 0;
        }
        previous = id;
        data += 8 + length;
        size -= 8 + length;
    }
    return 1;
}

#endif
