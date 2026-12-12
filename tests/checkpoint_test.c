// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "sa_deferred.h"
#include "sa_restore.h"
#include <assert.h>

/* Use the production codec and pinned game tables. Player functions act as distinct identities. */
SaveContext gSaveContext;
void Player_Action_4(Player* player, PlayState* play) { (void)player; (void)play; }
void Player_Action_10(Player* player, PlayState* play) { (void)player; (void)play; }
void Player_Action_13(Player* player, PlayState* play) { (void)player; (void)play; }
static void unrelated(Player* player, PlayState* play) { (void)player; (void)play; }
unsigned long recomp_get_config_u32(const char* key) { (void)key; return 0; }
int recomp_printf(const char* format, ...) { (void)format; return 0; }
void* Lib_MemCpy(void* dst, void* src, size_t n) { return __builtin_memcpy(dst, src, n); }

static SaCheckpoint original, decoded_a, decoded_b;
static u8 payload[SA_PAYLOAD_MAX], second[SA_PAYLOAD_MAX];

static void clear_fixture(SaCheckpoint* s) {
    __builtin_memset(s, 0, sizeof(*s));
    s->save.entrance = ENTRANCE(WOODFALL, 0);
    s->scene = Entrance_GetSceneIdAbsolute(s->save.entrance);
    s->spawn = Entrance_GetSpawnNum(s->save.entrance);
    s->rooms = 1;
    s->save.playerForm = PLAYER_FORM_HUMAN;
    s->save.day = s->save.eventDayCount = 1;
    s->save.time = CLOCK_TIME(17, 47);
    s->position.x = 13.25f;
    s->save.saveInfo.playerData.health = s->save.saveInfo.playerData.healthCapacity = 48;
    __builtin_memset(s->save.saveInfo.inventory.items, ITEM_NONE, sizeof(s->save.saveInfo.inventory.items));
    __builtin_memset(&s->save.saveInfo.equips, ITEM_NONE, sizeof(s->save.saveInfo.equips));
    s->save.saveInfo.equips.equipment = EQUIP_VALUE_SWORD_KOKIRI;
    s->save.saveInfo.equips.buttonItems[0][0] = ITEM_SWORD_KOKIRI;
    s->flags.switches[2] = 4;
}

static int decode(SaCheckpoint* model) {
    const int size = sa_checkpoint_codec(model, payload, sizeof(payload), false);
    assert(size == 17968);
    return sa_checkpoint_codec(&decoded_a, payload, size, true) && sa_checkpoint_valid(&decoded_a);
}

static void restore_transitions(void) {
    SaRestoreState state = {0};
    assert(!sa_restore_step(&state, SA_RESTORE_INITIALIZED) && state.phase == SA_RESTORE_IDLE);
    assert(sa_restore_step(&state, SA_RESTORE_START) && state.phase == SA_RESTORE_DESTROY);
    assert(!sa_restore_step(&state, SA_RESTORE_START));
    assert(sa_restore_step(&state, SA_RESTORE_TRANSITION_FAILED) && state.phase == SA_RESTORE_IDLE);
    assert(sa_restore_step(&state, SA_RESTORE_START));
    assert(!sa_restore_step(&state, SA_RESTORE_INITIALIZING));
    assert(sa_restore_step(&state, SA_RESTORE_DESTROYED));
    assert(sa_restore_step(&state, SA_RESTORE_INITIALIZING));
    assert(sa_restore_step(&state, SA_RESTORE_REJECTED) && state.phase == SA_RESTORE_ROLLBACK);
    assert(sa_restore_step(&state, SA_RESTORE_START) && state.rolling_back);
    assert(sa_restore_step(&state, SA_RESTORE_DESTROYED));
    assert(sa_restore_step(&state, SA_RESTORE_INITIALIZING));
    assert(sa_restore_step(&state, SA_RESTORE_INITIALIZED));
    assert(sa_restore_step(&state, SA_RESTORE_REJECTED) && state.phase == SA_RESTORE_REQUIRED);
    assert(!sa_restore_step(&state, SA_RESTORE_START) && state.phase == SA_RESTORE_REQUIRED);
    assert(sa_restore_step(&state, SA_RESTORE_RETRY_RECOVERY) && state.phase == SA_RESTORE_ROLLBACK);
    assert(sa_restore_step(&state, SA_RESTORE_HANDOFF_LOST) && state.phase == SA_RESTORE_REQUIRED);
    assert(sa_restore_step(&state, SA_RESTORE_RETURN_TITLE) && state.phase == SA_RESTORE_TITLE);
    assert(sa_restore_step(&state, SA_RESTORE_TITLE_DISPATCHED) && state.phase == SA_RESTORE_IDLE);

    state = (SaRestoreState){0};
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
        assert(sa_restore_step(&state, SA_RESTORE_START));
        assert(sa_restore_step(&state, SA_RESTORE_DESTROYED));
        assert(sa_restore_step(&state, SA_RESTORE_INITIALIZING));
        assert(sa_restore_step(&state, SA_RESTORE_INITIALIZED));
        assert(!sa_restore_step(&state, SA_RESTORE_INITIALIZED));
        if (attempt == 0) {
            assert(sa_restore_step(&state, SA_RESTORE_REJECTED));
        } else {
            assert(!sa_restore_step(&state, SA_RESTORE_VERIFIED));
            assert(sa_restore_step(&state, SA_RESTORE_SIMULATE) && state.phase == SA_RESTORE_STABILIZE);
            assert(sa_restore_step(&state, SA_RESTORE_VERIFIED) && state.phase == SA_RESTORE_IDLE);
        }
    }
}

static void test_deferred_deadline(void) {
    assert(sa_deferred_decision(9, 10, 4, 4, 0, 1) == SA_DEFER_CAPTURE);
    assert(sa_deferred_decision(9, 10, 4, 4, 1, 1) == SA_DEFER_WAIT);
    assert(sa_deferred_decision(9, 10, 4, 4, 0, 0) == SA_DEFER_WAIT);
    assert(sa_deferred_decision(10, 10, 4, 4, 1, 1) == SA_DEFER_EXPIRED);
    assert(sa_deferred_decision(11, 10, 4, 4, 0, 1) == SA_DEFER_EXPIRED);
    assert(sa_deferred_decision(4, 10, 4, 3, 0, 1) == SA_DEFER_STALE);
}

static void test_flash_guard(void) {
    SaFlashGuard guard = {0};
    assert(!sa_flash_may_write(&guard));
    sa_flash_submit(&guard);
    assert(sa_flash_may_write(&guard));
    assert(!sa_flash_begin(&guard) && !guard.inhibited);
    guard.request = SA_FLASH_NONE;
    assert(sa_flash_begin(&guard) && !guard.denied);
    sa_flash_submit(&guard);
    assert(guard.denied && guard.request == SA_FLASH_REFUSED && !sa_flash_may_write(&guard));
    assert(sa_flash_begin(&guard) && !guard.denied && guard.inhibited);
    guard.inhibited = 0;
    assert(!sa_flash_may_write(&guard));
    guard.request = SA_FLASH_NONE;
    sa_flash_submit(&guard);
    assert(sa_flash_may_write(&guard));
}

static void test_player_actions(void) {
    Player player = {0};
    player.actionFunc = unrelated;
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
    player.actionFunc = Player_Action_4;
    assert(sa_player_action(&player) == SA_PLAYER_STAND);
    player.av2.actionVar2 = 1;
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
    player.av2.actionVar2 = 0;
    player.actionFunc = Player_Action_10;
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
    player.unk_B4E = 1200;
    assert(sa_player_action(&player) == SA_PLAYER_TURN);
    player.actionFunc = Player_Action_4;
    player.actor.speed = 2.0f;
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
    player.actionFunc = Player_Action_13;
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
    player.linearVelocity = 2.0f;
    for (unsigned form = PLAYER_FORM_GORON; form <= PLAYER_FORM_HUMAN; ++form) {
        player.transformation = form;
        assert(sa_player_action(&player) == SA_PLAYER_MOVE);
    }
    player.linearVelocity = __builtin_nanf("");
    assert(sa_player_action(&player) == SA_PLAYER_LEGACY);
}

static void test_actor_codec(void) {
    clear_fixture(&original);
    original.player_action = SA_PLAYER_STAND;
    original.world.present = true;
    original.world.count = 2;
    original.world.coverage = SA_WORLD_PUZZLES_REBUILD | SA_WORLD_NPCS_REBUILD;
    original.world.records[0] = (SaActorRecord){
        .origin = SA_ACTOR_SETUP, .ordinal = 2, .id = ACTOR_EN_BOX, .state = SA_ACTOR_CHEST_OPEN,
        .placement = {1, 20, -40}, .rotation = {180, 90, 0}, .position = {1, 20, -40},
    };
    original.world.records[1] = original.world.records[0];
    ++original.world.records[1].ordinal;
    const unsigned size = sa_checkpoint_codec(&original, payload, sizeof(payload), false);
    assert(size == 17968 + 9 + 8 + SA_ACTORS_HEADER_SIZE + 2 * SA_ACTOR_RECORD_SIZE);
    assert(sa_checkpoint_codec(&decoded_a, payload, size, true) && sa_checkpoint_valid(&decoded_a));
    assert(decoded_a.world.present && decoded_a.world.count == 2 && decoded_a.world.records[1].ordinal == 3);
    assert(sa_checkpoint_codec(&decoded_a, second, sizeof(second), false) == (int)size);
    assert(__builtin_memcmp(payload, second, size) == 0);
    decoded_a.world.records[1].ordinal = 2;
    assert(!sa_checkpoint_valid(&decoded_a));
    decoded_a.world.records[1].ordinal = 3;
    decoded_a.world.records[0].state = SA_ACTOR_DOOR_READY;
    assert(!sa_checkpoint_valid(&decoded_a));
    decoded_a.world.records[0].state = SA_ACTOR_CHEST_OPEN;
    decoded_a.world.records[0].detail = SA_CHEST_PLAYER_PARENT;
    assert(!sa_checkpoint_valid(&decoded_a));
    decoded_a.world.coverage |= SA_WORLD_IDENTITIES;
    assert(sa_checkpoint_valid(&decoded_a));
    assert(sa_checkpoint_codec(&decoded_a, second, sizeof(second), false) == (int)size);
    assert(sa_checkpoint_codec(&decoded_b, second, size, true) && sa_checkpoint_valid(&decoded_b));
    assert(decoded_b.world.records[0].detail == SA_CHEST_PLAYER_PARENT);
    decoded_a.world.records[0].state = SA_ACTOR_CHEST_CLOSED;
    assert(!sa_checkpoint_valid(&decoded_a));
    decoded_a.world.records[0].state = SA_ACTOR_CHEST_OPEN;
    decoded_a.world.records[0].detail = SA_CHEST_PLAYER_PARENT + 1;
    assert(!sa_checkpoint_valid(&decoded_a));
    decoded_a.world.records[0].detail = 0;
    decoded_a.world.records[0].position.y = __builtin_nanf("");
    assert(!sa_checkpoint_valid(&decoded_a));
    assert(!sa_checkpoint_codec(&decoded_a, payload, size - 1, true));

    /* Exercise arbitrary truncations, malformed required sections, unknown versions and
       boundary mutations across both actor records. Storage CRC is tested separately. */
    const unsigned start = 17968;
    u32 random = 0xf0ac2026u;
    unsigned invalid = 0;
    for (unsigned i = 0; i < 2048; ++i) {
        __builtin_memcpy(second, payload, size);
        for (unsigned j = 0; j < 1 + (i % 5); ++j) {
            random = random * 1664525u + 1013904223u;
            second[start + ((random >> 8) % (size - start))] ^= 1u << (random & 7);
        }
        const unsigned length = i % 4 ? size : start + (random % (size - start));
        if (!sa_checkpoint_codec(&decoded_b, second, length, true) || !sa_checkpoint_valid(&decoded_b)) {
            ++invalid;
        } else {
            const int canonical = sa_checkpoint_codec(&decoded_b, second, sizeof(second), false);
            assert(canonical > 0 && canonical <= (int)length);
            assert(sa_checkpoint_codec(&decoded_a, second, canonical, true) == canonical && sa_checkpoint_valid(&decoded_a));
        }
    }
    assert(invalid > 1024);
}

static void test_actor_contracts(void) {
    static const SaActorRecord cases[] = {
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_EN_BOX, .state = SA_ACTOR_CHEST_CLOSED },
        { .origin = SA_ACTOR_TRANSITION, .id = ACTOR_EN_DOOR, .state = SA_ACTOR_DOOR_READY },
        { .origin = SA_ACTOR_TRANSITION, .id = ACTOR_DOOR_SHUTTER, .state = SA_ACTOR_SHUTTER_SWITCH_ON },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_OBJ_OSHIHIKI, .state = SA_ACTOR_BLOCK_RESTING, .detail = 10,
          .position = {60, 0, 0} },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_EN_ITEM00, .state = SA_ACTOR_ITEM_TAKEN, .params = 0x100 | ITEM00_SMALL_KEY },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_OBJ_SWITCH, .state = SA_ACTOR_SWITCH_DOWN, .params = 0x25, .detail = 6 },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_OBJ_SWITCH, .state = SA_ACTOR_SWITCH_UP, .params = 0x13, .detail = 10 },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_OBJ_SWITCH, .state = SA_ACTOR_SWITCH_DOWN, .params = 2 },
        { .origin = SA_ACTOR_SETUP, .id = ACTOR_BG_F40_FLIFT, .state = SA_ACTOR_LIFT_TRAVEL, .detail = 96,
          .position = {0, 512, 0} },
    };
    clear_fixture(&original);
    original.player_action = SA_PLAYER_STAND;
    original.world.present = true;
    original.world.count = 1;
    for (unsigned i = 0; i < ARRAY_COUNT(cases); ++i) {
        original.world.records[0] = cases[i];
        const int size = sa_checkpoint_codec(&original, payload, sizeof(payload), false);
        assert(size > 0);
        assert(sa_checkpoint_codec(&decoded_a, payload, size, true) == size && sa_checkpoint_valid(&decoded_a));
        assert(sa_checkpoint_codec(&decoded_a, second, sizeof(second), false) == size);
        assert(__builtin_memcmp(payload, second, size) == 0);
        ++decoded_a.world.records[0].origin;
        assert(!sa_checkpoint_valid(&decoded_a));
        decoded_a.world.records[0] = cases[i];
        decoded_a.world.records[0].detail = 0xff;
        assert(!sa_checkpoint_valid(&decoded_a));
    }
    original.world.records[0] = cases[3];
    original.dynamic_floor = true;
    assert(sa_checkpoint_valid(&original));
    original.floor_ordinal = 1;
    assert(!sa_checkpoint_valid(&original));
    original.floor_ordinal = 0;
    original.world.records[0] = cases[0];
    assert(!sa_checkpoint_valid(&original));
    original.dynamic_floor = false;
    original.world.records[0].state = SA_ACTOR_REBUILT;
    original.world.records[0].detail = 0;
    original.world.records[0].position = (Vec3f){
        original.world.records[0].placement.x, original.world.records[0].placement.y, original.world.records[0].placement.z,
    };
    assert(!sa_world_valid(&original.world));
    original.world.coverage |= SA_WORLD_IDENTITIES;
    assert(!sa_world_valid(&original.world));
    original.world.coverage |= SA_WORLD_PUZZLES_REBUILD;
    assert(sa_world_valid(&original.world));
    original.world.records[1] = original.world.records[0];
    original.world.count = 2;
    assert(!sa_world_valid(&original.world));
}

static u8 extension_value = 23;
static bool extension_failure;

static unsigned test_extension_capture(PlayState* play, u8* output, unsigned capacity) {
    output[0] = extension_value;
    return 1;
}

static int test_extension_valid(const u8* data, unsigned size) {
    return size == 1 && data[0] >= 22 && data[0] <= 24;
}

static int test_extension_restore(PlayState* play, const u8* data, unsigned size) {
    if (extension_failure || !test_extension_valid(data, size)) return false;
    extension_value = data[0];
    return true;
}

static int test_extension_verify(PlayState* play, const u8* data, unsigned size, SaParticipantPhase phase) {
    return size == 1 && extension_value == data[0] + (phase == SA_PARTICIPANT_AFTER_SIMULATION);
}

static void test_participant(void) {
    SaParticipant descriptor = {
        .identity = 0x1234, .schema = 1, .required = true,
        .capture = test_extension_capture, .validate = test_extension_valid, .restore = test_extension_restore,
    };
    assert(!sa_register_participant(SA_PARTICIPANT_API + 1, &descriptor));
    descriptor.dependency = 99;
    assert(!sa_register_participant(SA_PARTICIPANT_API, &descriptor));
    descriptor.dependency = 0;
    assert(sa_register_participant_phased(SA_PARTICIPANT_PHASE_API, &descriptor, test_extension_verify));
    assert(!sa_register_participant_phased(SA_PARTICIPANT_PHASE_API, &descriptor, test_extension_verify));
    clear_fixture(&original);
    assert(!sa_participants_validate(&original.participants));
    assert(sa_participants_capture(NULL, &original.participants));
    assert(original.participants.count == 1);
    const int size = sa_checkpoint_codec(&original, payload, sizeof(payload), false);
    assert(size == 17968 + 8 + 1 + 8 + 1);
    assert(sa_checkpoint_codec(&decoded_b, payload, size, true) == size);
    assert(sa_participants_validate(&decoded_b.participants));
    u32 failed = 0;
    assert(sa_participants_restore(NULL, &decoded_b.participants, &failed));
    assert(sa_participants_verify(NULL, &decoded_b.participants, SA_PARTICIPANT_AFTER_RESTORE, &failed));
    assert(!sa_participants_verify(NULL, &decoded_b.participants, SA_PARTICIPANT_AFTER_SIMULATION, &failed));
    assert(failed == descriptor.identity);
    ++extension_value;
    assert(sa_participants_verify(NULL, &decoded_b.participants, SA_PARTICIPANT_AFTER_SIMULATION, &failed));
    extension_failure = true;
    assert(!sa_participants_restore(NULL, &decoded_b.participants, &failed));
    assert(failed == descriptor.identity);
    extension_failure = false;
    ++decoded_b.participants.entries[0].schema;
    assert(!sa_participants_validate(&decoded_b.participants));
    decoded_b.participants = original.participants;
    decoded_b.participants.entries[1] = decoded_b.participants.entries[0];
    decoded_b.participants.count = 2;
    assert(!sa_participants_validate(&decoded_b.participants));
    ++decoded_b.participants.entries[1].identity;
    assert(!sa_participants_validate(&decoded_b.participants));
    decoded_b.participants.entries[1].required = false;
    assert(sa_participants_validate(&decoded_b.participants));
    decoded_b.participants.entries[1].size = SA_PARTICIPANT_DATA_MAX + 1;
    assert(!sa_participants_validate(&decoded_b.participants));
}

int putchar(int byte);

int main(int argc, char** argv) {
    if (argc > 1 && argv[1][0] == '-') {
        clear_fixture(&original);
        assert(decode(&original));
        for (unsigned i = 0; i < 17968; ++i) {
            assert(putchar(payload[i]) != -1);
        }
        return 0;
    }
    restore_transitions();
    test_flash_guard();
    test_deferred_deadline();
    test_player_actions();
    test_actor_codec();
    test_actor_contracts();
    test_participant();
    clear_fixture(&original);
    assert(decode(&original));
    __builtin_memset(&decoded_b, 0x6d, sizeof(decoded_b));
    assert(sa_checkpoint_codec(&decoded_b, payload, 17968, true) == 17968);
    assert(__builtin_memcmp(&decoded_a, &decoded_b, sizeof(decoded_a)) == 0);
    assert(sa_checkpoint_codec(&decoded_b, second, sizeof(second), false) == 17968);
    assert(__builtin_memcmp(payload, second, 17968) == 0);
    __builtin_memset(&gSaveContext, 0x61, sizeof(gSaveContext));
    __builtin_memcpy(gSaveContext.save.saveInfo.playerData.playerName, "TESTLINK", 8);
    __builtin_memcpy(gSaveContext.save.saveInfo.playerData.newf, "ZELDA3", 6);
    gSaveContext.save.isOwlSave = 2;
    gSaveContext.save.cutsceneIndex = 0xffef;
    gSaveContext.save.saveInfo.checksum = 0x7755;
    gSaveContext.save.saveInfo.unk_E5C = 0xa2b4c6d8;
    sa_restore_core(&decoded_a);
    assert(__builtin_memcmp(gSaveContext.save.saveInfo.playerData.playerName, "TESTLINK", 8) == 0);
    assert(__builtin_memcmp(gSaveContext.save.saveInfo.playerData.newf, "ZELDA3", 6) == 0);
    assert(gSaveContext.save.isOwlSave == 2);
    assert(gSaveContext.save.cutsceneIndex == 0xffef);
    assert(gSaveContext.save.saveInfo.checksum == 0x7755);
    assert(gSaveContext.save.saveInfo.unk_E5C == 0xa2b4c6d8);
    assert(gSaveContext.save.saveInfo.inventory.items[SLOT_BOW] == ITEM_NONE);

    original.save.saveInfo.inventory.items[SLOT_BOW] = ITEM_MASK_DEKU;
    assert(!decode(&original));
    original.save.saveInfo.inventory.items[SLOT_BOW] = ITEM_NONE;
    original.save.saveInfo.equips.equipment = 0xf0;
    assert(!decode(&original));
    original.save.saveInfo.equips.equipment = 0;
    original.room = 1;
    assert(!decode(&original));
    original.room = 0;
    original.flags.chest = 1;
    assert(!decode(&original));
    original.flags.chest = 0;
    original.position.x = __builtin_nanf("");
    assert(!decode(&original));
    original.position.x = __builtin_inff();
    assert(!decode(&original));
    original.position.x = 123.f;
    original.eventInf[EVENTINF_32 >> 4] = 1 << (EVENTINF_32 & 0xf);
    assert(!decode(&original));
    original.eventInf[EVENTINF_32 >> 4] = 0;
    original.save.saveInfo.inventory.upgrades = 7;
    assert(!decode(&original));
    original.save.saveInfo.inventory.upgrades = 0;
    u32 random = 0x4d4d5341;
    for (unsigned i = 0; i < 4096; ++i) {
        clear_fixture(&original);
        random = random * 1664525u + 1013904223u;
        switch ((random >> 24) & 3) {
            case 0: original.save.saveInfo.inventory.items[(random >> 8) % 48] = ITEM_RUPEE_HUGE; break;
            case 1: original.save.saveInfo.equips.equipment = (random & 0xff00) | 0x70; break;
            case 2: original.room = 1 + (random % 200); break;
            default: original.position.y = -26000.0f - (random % 1600); break;
        }
        assert(!decode(&original));
    }
    clear_fixture(&original);
    original.on_foot_movement = true;
    original.previous_position = original.position;
    original.previous_position.x -= 4.0f;
    original.velocity.x = original.actor_speed = original.linear_velocity = 4.0f;
    assert(sa_checkpoint_codec(&original, payload, sizeof(payload), false) == 18008);
    assert(sa_checkpoint_codec(&decoded_a, payload, 18008, true) && sa_checkpoint_valid(&decoded_a));
    assert(decoded_a.linear_velocity == 4.0f && decoded_a.previous_position.x == original.previous_position.x);
    decoded_a.linear_velocity = __builtin_nanf("");
    assert(!sa_checkpoint_valid(&decoded_a));
    clear_fixture(&original);
    assert(decode(&original));
    const u8 extension[9] = { 0x80, 1, 0, 1, 0, 0, 0, 1, 42 };
    __builtin_memcpy(payload + 17968, extension, sizeof(extension));
    assert(sa_checkpoint_codec(&decoded_b, payload, 17977, true) == 17977 && sa_checkpoint_valid(&decoded_b));
    payload[17968] = 0;
    assert(!sa_checkpoint_codec(&decoded_b, payload, 17977, true));
    for (unsigned size = 0; size < 17968; ++size) {
        assert(!sa_checkpoint_codec(&decoded_b, payload, size, true));
    }
}
