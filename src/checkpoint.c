// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "recompconfig.h"
#include "recomputils.h"
#ifndef SA_PRODUCTION_ABI
#include "regs.h"
#include "libc64/qrand.h"
#include "overlays/kaleido_scope/ovl_kaleido_scope/z_kaleido_scope.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#endif
#include "sa_scene_bounds.h"

_Static_assert(sizeof(float) == 4 && __FLT_RADIX__ == 2 && __FLT_MANT_DIG__ == 24,
               "The checkpoint format requires IEEE binary32 coordinates");
_Static_assert(BOTTLE_MAX * 2 == SA_BOTTLE_SECTION_SIZE, "Bottle timer encoding must include all bottles");

void Player_Action_4(Player* player, PlayState* play);
void Player_Action_10(Player* player, PlayState* play);
void Player_Action_13(Player* player, PlayState* play);
extern u8 sIsBottleTimerPaused;

SaPlayerAction sa_player_action(const Player* player) {
    if (player->av2.actionVar2 != 0 || player->unk_AA5 != PLAYER_UNKAA5_0) {
        return SA_PLAYER_LEGACY;
    }
    if (player->actionFunc == Player_Action_4 && player->linearVelocity == 0.0f && player->actor.speed == 0.0f) {
        return SA_PLAYER_STAND;
    }
    if (player->actionFunc == Player_Action_10 && player->linearVelocity == 0.0f &&
        player->actor.speed == 0.0f && player->unk_B4E == 1200) {
        return SA_PLAYER_TURN;
    }
    if (player->actionFunc == Player_Action_13 && player->linearVelocity > 0.0f && player->linearVelocity <= 12.0f) {
        return SA_PLAYER_MOVE;
    }
    return SA_PLAYER_LEGACY;
}

typedef struct Archive {
    u8* bytes;
    unsigned size;
    unsigned offset;
    int reading;
    int valid;
} Archive;

static u32 field(Archive* a, unsigned width, u32 value) {
    if (!a->valid || width > a->size - a->offset) {
        a->valid = false;
        return value;
    }
    u8* cursor = a->bytes + a->offset;
    a->offset += width;
    if (a->reading) {
        return sa_get(cursor, width);
    }
    sa_put(cursor, width, value);
    return value;
}

static void bytes(Archive* a, void* value, unsigned count) {
    if (!a->valid || count > a->size - a->offset) {
        a->valid = false;
        return;
    }
    u8* target = a->bytes + a->offset;
    u8* source = value;
    for (unsigned i = 0; i < count; ++i) {
        if (a->reading) {
            source[i] = target[i];
        } else {
            target[i] = source[i];
        }
    }
    a->offset += count;
}

static float real(Archive* a, float value) {
    union { float real; u32 bits; } bits = { .real = value };
    bits.bits = field(a, 4, bits.bits);
    return bits.real;
}

#define U8(x) ((x) = (__typeof__(x))field(a, 1, (u32)(x)))
#define U16(x) ((x) = (__typeof__(x))field(a, 2, (u32)(x)))
#define FIELD32(x) ((x) = (__typeof__(x))field(a, 4, (u32)(x)))
#define BYTES(x) bytes(a, (x), sizeof(x))
#define VEC3S(v) do { U16((v).x); U16((v).y); U16((v).z); } while (0)
#define VEC3F(v) do { (v).x = real(a, (v).x); (v).y = real(a, (v).y); (v).z = real(a, (v).z); } while (0)

static unsigned section_begin_revision(Archive* a, u16 id, unsigned* version) {
    const u32 read_id = field(a, 2, id);
    *version = field(a, 2, *version);
    if (read_id != id) a->valid = false;
    const unsigned start = a->offset;
    field(a, 4, 0);
    return start;
}

static unsigned section_begin(Archive* a, u16 id) {
    unsigned version = 1;
    const unsigned start = section_begin_revision(a, id, &version);
    if (version != 1) a->valid = false;
    return start;
}

static void section_end(Archive* a, unsigned start) {
    if (!a->valid || a->offset < start + 4) {
        a->valid = false;
        return;
    }
    const unsigned actual = a->offset - start - 4;
    if (a->reading) {
        a->valid = sa_get(a->bytes + start, 4) == actual;
    } else {
        sa_put(a->bytes + start, 4, actual);
    }
}

static void time_fields(Archive* a, SaCheckpoint* s) {
    const unsigned start = section_begin(a, 1);
    FIELD32(s->save.day);
    FIELD32(s->save.eventDayCount);
    U16(s->save.time);
    U16(s->skyboxTime);
    FIELD32(s->save.isNight);
    FIELD32(s->save.timeSpeedOffset);
    U16(s->timeSpeed);
    section_end(a, start);
}

static void core_fields(Archive* a, SaCheckpoint* s) {
    SaveInfo* info = &s->save.saveInfo;
    SavePlayerData* p = &info->playerData;
    Inventory* inv = &info->inventory;
    const unsigned start = section_begin(a, 2);
    U8(s->save.isFirstCycle);
    U8(s->save.linkAge);
    U8(s->save.snowheadCleared);
    U8(s->save.hasTatl);
    U8(s->save.equippedMask);
    U16(s->save.owlWarpId);
    U16(p->threeDayResetCount);
    U16(p->healthCapacity);
    U16(p->health);
    U8(p->magicLevel);
    U8(p->magic);
    U16(s->magicCapacity);
    U16(p->rupees);
    U16(p->swordHealth);
    U16(p->tatlTimer);
    U8(p->isMagicAcquired);
    U8(p->isDoubleMagicAcquired);
    U8(p->doubleDefense);
    U8(p->unk_1F);
    U8(p->owlWarpId);
    U16(p->owlActivationFlags);
    U8(p->unk_24);
    U16(p->savedSceneId);
    BYTES(info->equips.buttonItems);
    BYTES(info->equips.cButtonSlots);
    U16(info->equips.equipment);
    BYTES(inv->items);
    BYTES(inv->ammo);
    FIELD32(inv->upgrades);
    FIELD32(inv->questItems);
    BYTES(inv->dungeonItems);
    BYTES(inv->dungeonKeys);
    U8(inv->defenseHearts);
    BYTES(inv->strayFairies);
    BYTES(inv->dekuPlaygroundPlayerName);
    BYTES(info->weekEventReg);
    BYTES(s->eventInf);
    U8(s->dogIsLost);
    U16(s->jinx);
    BYTES(s->masksOnMoon);
    FIELD32(info->regionsVisited);
    FIELD32(info->worldMapCloudVisibility);
    for (unsigned i = 0; i < ARRAY_COUNT(info->scenesVisible); ++i) {
        FIELD32(info->scenesVisible[i]);
    }
    FIELD32(info->skullTokenCount);
    FIELD32(info->stolenItems);
    FIELD32(info->unk_EA0);
    for (unsigned i = 0; i < ARRAY_COUNT(info->unk_E64); ++i) {
        FIELD32(info->unk_E64[i]);
    }
    for (unsigned i = 0; i < ARRAY_COUNT(info->unk_EA8); ++i) {
        FIELD32(info->unk_EA8[i]);
    }
    for (unsigned i = 0; i < ARRAY_COUNT(info->dekuPlaygroundHighScores); ++i) {
        FIELD32(info->dekuPlaygroundHighScores[i]);
    }
    for (unsigned i = 0; i < ARRAY_COUNT(info->highScores); ++i) {
        FIELD32(info->highScores[i]);
    }
    U8(info->unk_F40);
    U8(info->scarecrowSpawnSongSet);
    BYTES(info->scarecrowSpawnSong);
    U8(info->bombersCaughtNum);
    BYTES(info->bombersCaughtOrder);
    U16(info->horseData.sceneId);
    VEC3S(info->horseData.pos);
    U16(info->horseData.yaw);
    FIELD32(info->pictoFlags0);
    FIELD32(info->pictoFlags1);
    BYTES(s->picto);
    section_end(a, start);
}

static void scene_fields(Archive* a, SaCheckpoint* s) {
    const unsigned start = section_begin(a, 3);
    FIELD32(s->save.entrance);
    U16(s->scene);
    U8(s->room);
    U8(s->rooms);
    U16(s->spawn);
    for (unsigned i = 0; i < ARRAY_COUNT(s->respawn); ++i) {
        RespawnData* r = &s->respawn[i];
        VEC3F(r->pos);
        U16(r->yaw);
        U16(r->playerParams);
        U16(r->entrance);
        U8(r->roomIndex);
        U8(r->data);
        FIELD32(r->tempSwitchFlags);
        FIELD32(r->unk_18);
        FIELD32(r->tempCollectFlags);
    }
    for (unsigned i = 0; i < ARRAY_COUNT(s->cycle); ++i) {
        PermanentSceneFlags* p = &s->save.saveInfo.permanentSceneFlags[i];
        CycleSceneFlags* c = &s->cycle[i];
        FIELD32(p->chest);
        FIELD32(p->switch0);
        FIELD32(p->switch1);
        FIELD32(p->clearedRoom);
        FIELD32(p->collectible);
        FIELD32(p->unk_14);
        FIELD32(p->rooms);
        FIELD32(c->chest);
        FIELD32(c->switch0);
        FIELD32(c->switch1);
        FIELD32(c->clearedRoom);
        FIELD32(c->collectible);
    }
    FIELD32(s->flags.chest);
    FIELD32(s->flags.clearedRoom);
    FIELD32(s->flags.clearedRoomTemp);
    for (unsigned i = 0; i < 4; ++i) {
        FIELD32(s->flags.switches[i]);
        FIELD32(s->flags.collectible[i]);
    }
    section_end(a, start);
}

static void player_fields(Archive* a, SaCheckpoint* s) {
    const unsigned start = section_begin(a, 4);
    U8(s->save.playerForm);
    U16(s->yaw);
    VEC3S(s->shapeRotation);
    VEC3S(s->worldRotation);
    VEC3F(s->position);
    section_end(a, start);
}

static void locomotion_fields(Archive* a, SaCheckpoint* s) {
    const unsigned start = section_begin(a, SA_LOCOMOTION_SECTION);
    VEC3F(s->previous_position);
    VEC3F(s->velocity);
    s->linear_velocity = real(a, s->linear_velocity);
    s->actor_speed = real(a, s->actor_speed);
    section_end(a, start);
}

static void actor_fields(Archive* a, SaWorld* world) {
    unsigned version = world->coverage & SA_WORLD_IDENTITIES ? SA_ACTORS_REVISION : 1;
    const unsigned start = section_begin_revision(a, SA_ACTORS_SECTION, &version);
    U16(world->count);
    U8(world->coverage);
    if ((version != 1 && version != SA_ACTORS_REVISION) ||
        ((world->coverage & SA_WORLD_IDENTITIES) != 0) != (version == SA_ACTORS_REVISION) ||
        world->count > SA_ACTOR_CAPACITY) {
        a->valid = false;
        return;
    }
    for (unsigned i = 0; i < world->count && a->valid; ++i) {
        SaActorRecord* record = &world->records[i];
        U8(record->origin);
        U8(record->ordinal);
        U16(record->id);
        U16(record->params);
        VEC3S(record->placement);
        VEC3S(record->rotation);
        U8(record->state);
        U8(record->detail);
        VEC3F(record->position);
    }
    section_end(a, start);
}

int sa_checkpoint_codec(SaCheckpoint* snapshot, u8* data, unsigned size, int reading) {
    if (reading) {
        bzero(snapshot, sizeof(*snapshot));
    }
    Archive a = { data, size, 0, reading, true };
    time_fields(&a, snapshot);
    core_fields(&a, snapshot);
    scene_fields(&a, snapshot);
    player_fields(&a, snapshot);
    if (reading && a.valid && a.size - a.offset >= 8) {
        snapshot->on_foot_movement = sa_get(data + a.offset, 2) == SA_LOCOMOTION_SECTION;
    }
    if (snapshot->on_foot_movement) {
        locomotion_fields(&a, snapshot);
    }
    if ((reading && a.valid && a.size - a.offset >= 8 && sa_get(data + a.offset, 2) == SA_PLAYER_ACTION_SECTION) ||
        (!reading && snapshot->player_action != SA_PLAYER_LEGACY)) {
        const unsigned start = section_begin(&a, SA_PLAYER_ACTION_SECTION);
        snapshot->player_action = field(&a, 1, snapshot->player_action);
        if (snapshot->player_action < SA_PLAYER_STAND || snapshot->player_action > SA_PLAYER_TURN) {
            a.valid = false;
        }
        section_end(&a, start);
    }
    if (reading && a.valid && a.size - a.offset >= 8) {
        snapshot->world.present = sa_get(data + a.offset, 2) == SA_ACTORS_SECTION;
    }
    if (snapshot->world.present) {
        actor_fields(&a, &snapshot->world);
    }
    bool timed_bottles = false;
    if (reading) {
        timed_bottles = a.valid && a.size - a.offset >= 8 && sa_get(data + a.offset, 2) == SA_BOTTLE_SECTION;
    } else {
        for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
            timed_bottles |= snapshot->bottle_centiseconds[i] != 0;
        }
    }
    if (timed_bottles) {
        const unsigned start = section_begin(&a, SA_BOTTLE_SECTION);
        for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
            snapshot->bottle_centiseconds[i] = field(&a, 2, snapshot->bottle_centiseconds[i]);
        }
        section_end(&a, start);
    }
    if ((reading && a.valid && a.size - a.offset >= 8 && sa_get(data + a.offset, 2) == SA_PARTICIPANT_SECTION) ||
        (!reading && snapshot->participants.count)) {
        const unsigned start = section_begin(&a, SA_PARTICIPANT_SECTION);
        SaParticipants* state = &snapshot->participants;
        if (reading || state->count <= SA_PARTICIPANT_MAX) {
            state->count = field(&a, 1, state->count);
        }
        if (!state->count || state->count > SA_PARTICIPANT_MAX) return 0;
        for (unsigned i = 0; i < state->count && a.valid; ++i) {
            SaParticipantState* value = &state->entries[i];
            value->identity = field(&a, 4, value->identity);
            value->schema = field(&a, 2, value->schema);
            value->required = field(&a, 1, value->required);
            value->size = field(&a, 1, value->size);
            if (!value->identity || !value->schema || !value->size || value->size > sizeof(value->bytes) ||
                value->required > 1) return 0;
            for (unsigned j = 0; j < i; ++j) {
                if (state->entries[j].identity == value->identity) return 0;
            }
            bytes(&a, value->bytes, value->size);
        }
        section_end(&a, start);
    }
    if (reading && a.valid && a.size - a.offset >= 8) {
        snapshot->environment_saved = sa_get(data + a.offset, 2) == SA_ENVIRONMENT_SECTION;
    }
    if (snapshot->environment_saved) {
        const unsigned start = section_begin(&a, SA_ENVIRONMENT_SECTION);
        snapshot->weather_mode = field(&a, 1, snapshot->weather_mode);
        snapshot->scene_time_speed = field(&a, 2, snapshot->scene_time_speed);
        snapshot->rng = field(&a, 4, snapshot->rng);
        section_end(&a, start);
    }
    if (reading && a.valid && a.size - a.offset >= 8) {
        snapshot->dynamic_floor = sa_get(data + a.offset, 2) == SA_SUPPORT_SECTION;
    }
    if (snapshot->dynamic_floor) {
        const unsigned start = section_begin(&a, SA_SUPPORT_SECTION);
        snapshot->floor_origin = field(&a, 1, snapshot->floor_origin);
        snapshot->floor_ordinal = field(&a, 1, snapshot->floor_ordinal);
        section_end(&a, start);
    }
    if (reading && a.valid) {
        a.valid = sa_optional_sections_valid(data + a.offset, size - a.offset);
        a.offset = size;
    }
    return a.valid ? (int)a.offset : 0;
}

static int entrance_valid(u32 entrance) {
    const unsigned scene = entrance >> 9;
    const unsigned spawn = (entrance >> 4) & 31;
    const unsigned layer = entrance & 15;
    return scene < ARRAY_COUNT(entrance_layers) && layer < entrance_layers[scene][spawn];
}

static int position_valid(const Vec3f* p) {
    return p->x > -32768.0f && p->x < 32768.0f &&
           p->y > -25000.0f && p->y < 32768.0f &&
           p->z > -32768.0f && p->z < 32768.0f;
}

int sa_world_valid(const SaWorld* world) {
    if (!world->present) {
        return true;
    }
    if (world->count > SA_ACTOR_CAPACITY || (world->coverage & ~SA_WORLD_FLAGS_MASK)) {
        return false;
    }
    int previous = -1;
    for (unsigned i = 0; i < world->count; ++i) {
        const SaActorRecord* record = &world->records[i];
        const int key = record->origin * 256 + record->ordinal;
        if (key <= previous || record->origin > SA_ACTOR_TRANSITION || !position_valid(&record->position) ||
            (record->origin == SA_ACTOR_TRANSITION && record->ordinal >= 64)) {
            return false;
        }
        previous = key;
        if (record->state == SA_ACTOR_REBUILT) {
            const bool transition = record->id == ACTOR_DOOR_SHUTTER ||
                                    (record->id == ACTOR_EN_DOOR && ((record->params >> 7) & 7) != 7);
            if (!(world->coverage & SA_WORLD_IDENTITIES) || !(world->coverage & sa_actor_rebuild_flag(record->id)) ||
                (!sa_setup_actor(record->id) && record->id != ACTOR_DOOR_SHUTTER) ||
                (record->origin == SA_ACTOR_TRANSITION) != transition ||
                (transition && record->params > 0x3ff) || record->detail ||
                record->position.x != record->placement.x || record->position.y != record->placement.y ||
                record->position.z != record->placement.z) {
                return false;
            }
            continue;
        }
        switch (record->id) {
            case ACTOR_EN_BOX: {
                const unsigned type = record->params >> 12;
                if (record->origin != SA_ACTOR_SETUP || (type != 0 && type != 2 && type != 5) ||
                    (record->state != SA_ACTOR_CHEST_CLOSED && record->state != SA_ACTOR_CHEST_OPEN) ||
                    (record->detail && (record->detail != SA_CHEST_PLAYER_PARENT || record->state != SA_ACTOR_CHEST_OPEN ||
                                        !(world->coverage & SA_WORLD_IDENTITIES)))) {
                    return false;
                }
                break;
            }
            case ACTOR_EN_DOOR: {
                const unsigned type = (record->params >> 7) & 7;
                if (record->state != SA_ACTOR_DOOR_READY || (record->detail != 0 && record->detail != 10) ||
                    (type != 0 && type != 1 && type != 7) ||
                    (record->origin == SA_ACTOR_SETUP) != (type == 7)) {
                    return false;
                }
                break;
            }
            case ACTOR_DOOR_SHUTTER:
                if (record->origin != SA_ACTOR_TRANSITION || record->state < SA_ACTOR_SHUTTER_FREE ||
                    record->state > SA_ACTOR_SHUTTER_SWITCH_ON || (record->detail != 0 && record->detail != 10)) {
                    return false;
                }
                break;
            case ACTOR_OBJ_OSHIHIKI:
                if (record->origin != SA_ACTOR_SETUP || record->state != SA_ACTOR_BLOCK_RESTING ||
                    record->detail > 10 || (record->params & 15) > 5 ||
                    fabsf(record->position.x - record->placement.x) > 3000.0f ||
                    fabsf(record->position.y - record->placement.y) > 3000.0f ||
                    fabsf(record->position.z - record->placement.z) > 3000.0f) {
                    return false;
                }
                break;
            case ACTOR_EN_ITEM00:
                if (record->origin != SA_ACTOR_SETUP || !(record->params & 0x7f00) || (record->params & 0x8000) ||
                    ((record->params & 0xff) != ITEM00_SMALL_KEY && (record->params & 0xff) > ITEM00_RUPEE_RED) ||
                    (record->state != SA_ACTOR_ITEM_AVAILABLE && record->state != SA_ACTOR_ITEM_TAKEN) || record->detail) {
                    return false;
                }
                break;
            case ACTOR_OBJ_SWITCH: {
                const unsigned type = OBJ_SWITCH_GET_TYPE(record);
                const unsigned subtype = OBJ_SWITCH_GET_SUBTYPE(record);
                if (record->origin != SA_ACTOR_SETUP || OBJ_SWITCH_IS_FROZEN(record) ||
                    (record->state != SA_ACTOR_SWITCH_UP && record->state != SA_ACTOR_SWITCH_DOWN)) {
                    return false;
                }
                const bool floor = type == OBJSWITCH_TYPE_FLOOR || type == OBJSWITCH_TYPE_FLOOR_LARGE;
                const bool crystal = type == OBJSWITCH_TYPE_CRYSTAL || type == OBJSWITCH_TYPE_CRYSTAL_TARGETABLE;
                const bool resets = subtype == OBJSWITCH_SUBTYPE_RESET || subtype == OBJSWITCH_SUBTYPE_RESET_INVERTED;
                if (floor ? (record->detail > 6 ||
                             ((record->detail != 0) != (record->state == SA_ACTOR_SWITCH_DOWN && resets)))
                          : crystal ? (record->detail > 10 || (subtype != OBJSWITCH_SUBTYPE_ONCE &&
                                       subtype != OBJSWITCH_SUBTYPE_TOGGLE && subtype != OBJSWITCH_SUBTYPE_SYNC))
                                    : (type != OBJSWITCH_TYPE_EYE || record->detail ||
                                       (subtype != OBJSWITCH_SUBTYPE_ONCE && subtype != OBJSWITCH_SUBTYPE_TOGGLE))) {
                    return false;
                }
                break;
            }
            case ACTOR_BG_F40_FLIFT: {
                const unsigned timer = record->detail & SA_LIFT_TIMER_MASK;
                const float y = record->position.y - record->placement.y;
                if (record->origin != SA_ACTOR_SETUP ||
                    (record->state != SA_ACTOR_LIFT_WAIT && record->state != SA_ACTOR_LIFT_TRAVEL) ||
                    timer > (record->state == SA_ACTOR_LIFT_WAIT ? 48 : 96) ||
                    record->position.x != record->placement.x || record->position.z != record->placement.z ||
                    y < -5.01f || y > 931.81f) {
                    return false;
                }
                break;
            }
            default:
                return false;
        }
    }
    return true;
}

static int movement_valid(const SaCheckpoint* s) {
    if (s->player_action > SA_PLAYER_TURN ||
        (s->player_action != SA_PLAYER_LEGACY && (s->player_action == SA_PLAYER_MOVE) != s->on_foot_movement)) {
        return false;
    }
    if (!s->on_foot_movement) {
        return true;
    }
    const Vec3f delta = { s->previous_position.x - s->position.x,
                         s->previous_position.y - s->position.y,
                         s->previous_position.z - s->position.z };
    return (s->player_action == SA_PLAYER_MOVE || s->save.playerForm == PLAYER_FORM_HUMAN) &&
           position_valid(&s->previous_position) &&
           delta.x >= -32.0f && delta.x <= 32.0f && delta.y >= -32.0f && delta.y <= 32.0f &&
           delta.z >= -32.0f && delta.z <= 32.0f && s->linear_velocity > 0.0f && s->linear_velocity <= 12.0f &&
           s->actor_speed >= 0.0f && s->actor_speed <= 12.0f && s->velocity.x >= -12.0f && s->velocity.x <= 12.0f &&
           s->velocity.z >= -12.0f && s->velocity.z <= 12.0f && s->velocity.y >= -8.0f && s->velocity.y <= 0.0f;
}

static int scene_supported(s16 scene) {
    switch (scene) {
        case SCENE_KAKUSIANA:
        case SCENE_SPOT00:
        case SCENE_LAST_BS:
        case SCENE_MITURIN_BS:
        case SCENE_HAKUGIN_BS:
        case SCENE_SEA_BS:
        case SCENE_INISIE_BS:
        case SCENE_SECOM:
            return false;
        default:
            return scene >= 0 && scene < SCENE_MAX && scene_room_counts[scene] != 0;
    }
}

static int inventory_item_valid(u8 item, unsigned slot) {
    if (item == ITEM_NONE) {
        return true;
    }
    if (slot >= SLOT_BOTTLE_1 && slot <= SLOT_BOTTLE_6) {
        return item >= ITEM_BOTTLE && item <= ITEM_OBABA_DRINK;
    }
    return item <= ITEM_MASK_GIANT && item != ITEM_OCARINA_FAIRY && item != ITEM_SLINGSHOT &&
           item != ITEM_LONGSHOT && item != ITEM_TINGLE_MAP && SLOT(item) == slot;
}

static unsigned upgrade_value(const Inventory* inventory, unsigned upgrade) {
    return (inventory->upgrades & gUpgradeMasks[upgrade]) >> gUpgradeShifts[upgrade];
}

static int inventory_valid(const Inventory* inventory, const SavePlayerData* player) {
    for (unsigned i = 0; i < ARRAY_COUNT(inventory->items); ++i) {
        if (!inventory_item_valid(inventory->items[i], i)) {
            return false;
        }
    }
    for (unsigned i = 0; i <= UPG_DEKU_NUTS; ++i) {
        if (upgrade_value(inventory, i) >= ARRAY_COUNT(gUpgradeCapacities[0])) {
            return false;
        }
    }
    const u16 wallet = gUpgradeCapacities[UPG_WALLET][upgrade_value(inventory, UPG_WALLET)];
    if (player->rupees > wallet || inventory->defenseHearts < 0 || inventory->defenseHearts > 20 ||
        (inventory->questItems >> 28) > 3) {
        return false;
    }
    // Capacity zero can coexist with ammo after giving up an item or receiving initial Bombchus.
    static const struct { u8 slot; u8 limit; } consumables[] = {
        { SLOT_BOW, 50 }, { SLOT_BOMB, 40 }, { SLOT_BOMBCHU, 40 }, { SLOT_DEKU_STICK, 30 },
        { SLOT_DEKU_NUT, 40 }, { SLOT_MAGIC_BEANS, 20 }, { SLOT_POWDER_KEG, 1 },
    };
    for (unsigned i = 0; i < ARRAY_COUNT(consumables); ++i) {
        const s8 ammo = inventory->ammo[consumables[i].slot];
        if (ammo < 0 || ammo > consumables[i].limit) {
            return false;
        }
    }
    for (unsigned i = 0; i < ARRAY_COUNT(inventory->dungeonKeys); ++i) {
        if (inventory->dungeonKeys[i] < -1) {
            return false;
        }
    }
    for (unsigned i = 0; i < ARRAY_COUNT(inventory->strayFairies); ++i) {
        if (inventory->strayFairies[i] < 0 || inventory->strayFairies[i] > 15) {
            return false;
        }
    }
    return true;
}

static int equipped_item_valid(u8 item, unsigned button) {
    if (item == ITEM_NONE || item == ITEM_FD) {
        return true;
    }
    if (button == EQUIP_SLOT_B) {
        return item == ITEM_BOW || item == ITEM_OCARINA_OF_TIME || item == ITEM_BOMB || item == ITEM_DEKU_NUT ||
               item == ITEM_BOMBCHU || item == ITEM_FISHING_ROD ||
               (item >= ITEM_SWORD_KOKIRI && item <= ITEM_SWORD_DEITY);
    }
    return item <= ITEM_BOW_LIGHT && item != ITEM_OCARINA_FAIRY && item != ITEM_SLINGSHOT &&
           item != ITEM_LONGSHOT && item != ITEM_TINGLE_MAP;
}

int sa_checkpoint_valid(const SaCheckpoint* s) {
    const SavePlayerData* p = &s->save.saveInfo.playerData;
    if (s->environment_saved && (s->weather_mode > WEATHER_MODE_SNOW || s->scene_time_speed > 254)) {
        return false;
    }
    for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
        if (s->bottle_centiseconds[i] && (s->bottle_centiseconds[i] > SECONDS_TO_TIMER(60) ||
            s->bottle_centiseconds[i] < 12 || s->save.saveInfo.inventory.items[SLOT_BOTTLE_1 + i] != ITEM_HOT_SPRING_WATER)) {
            return false;
        }
    }
    if (!movement_valid(s) || !sa_world_valid(&s->world) || !scene_supported(s->scene) || !entrance_valid(s->save.entrance) ||
        Entrance_GetSceneIdAbsolute(s->save.entrance) != s->scene ||
        Entrance_GetSpawnNum(s->save.entrance) != s->spawn || s->room >= s->rooms ||
        s->rooms != scene_room_counts[s->scene] || !position_valid(&s->position) ||
        s->save.playerForm <= PLAYER_FORM_FIERCE_DEITY || s->save.playerForm >= PLAYER_FORM_MAX ||
        s->save.day < 0 || s->save.day > 3 || s->save.eventDayCount < 0 || s->save.eventDayCount > 4 ||
        s->save.isNight < 0 || s->save.isNight > 1 || s->save.isFirstCycle > 1 ||
        s->save.equippedMask >= PLAYER_MASK_MAX || s->save.linkAge > 1 || s->save.hasTatl > 1 ||
        s->save.snowheadCleared > 1 || (s->save.owlWarpId >= OWL_WARP_MAX && s->save.owlWarpId != OWL_WARP_NONE) ||
        (p->owlWarpId >= OWL_WARP_MAX && p->owlWarpId != OWL_WARP_NONE) ||
        s->save.timeSpeedOffset < -32 ||
        s->save.timeSpeedOffset > 32 || s->timeSpeed < -32 || s->timeSpeed > 32 ||
        p->health < 1 || p->health > p->healthCapacity || p->healthCapacity > 320 ||
        p->magicLevel < 0 || p->magicLevel > 2 || s->magicCapacity < 0 ||
        s->magicCapacity > MAGIC_DOUBLE_METER || p->magic < 0 || p->magic > MAGIC_DOUBLE_METER ||
        p->rupees < 0 || p->rupees > 999 || p->isMagicAcquired > 1 ||
        p->isDoubleMagicAcquired > 1 || p->doubleDefense > 1) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] rejected fields scene=%d entrance=%04x spawn=%d room=%d/%d day=%d eventday=%d speed=%d offset=%d\n",
                          s->scene, s->save.entrance, s->spawn, s->room, s->rooms, s->save.day, s->save.eventDayCount,
                          s->timeSpeed, s->save.timeSpeedOffset);
            recomp_printf("[Save Anywhere] player fields form=%d mask=%d health=%d/%d magic=%d/%d level=%d rupees=%d\n",
                          s->save.playerForm, s->save.equippedMask, p->health, p->healthCapacity, p->magic,
                          s->magicCapacity, p->magicLevel, p->rupees);
        }
        return false;
    }
    if ((s->world.coverage & SA_WORLD_ROOM_CLEARED) &&
        (s->room >= 32 || !((s->flags.clearedRoom | s->flags.clearedRoomTemp) & (1u << s->room)))) {
        return false;
    }
    if (s->dynamic_floor) {
        bool found = false;
        if (!s->world.present) return false;
        for (unsigned i = 0; i < s->world.count; ++i) {
            const SaActorRecord* floor = &s->world.records[i];
            found |= floor->origin == s->floor_origin && floor->ordinal == s->floor_ordinal &&
                     (floor->state == SA_ACTOR_BLOCK_RESTING ||
                      (floor->id == ACTOR_OBJ_SWITCH && floor->state != SA_ACTOR_REBUILT &&
                       (OBJ_SWITCH_GET_TYPE(floor) == OBJSWITCH_TYPE_FLOOR ||
                                                       OBJ_SWITCH_GET_TYPE(floor) == OBJSWITCH_TYPE_FLOOR_LARGE)));
        }
        if (!found) return false;
    }
    const s16 original_scene = Play_GetOriginalSceneId(s->scene);
    const s16 room_scene = s->scene == SCENE_INISIE_R ? s->scene : original_scene;
    if (original_scene < 0 || (unsigned)original_scene >= ARRAY_COUNT(s->cycle) ||
        s->cycle[original_scene].chest != s->flags.chest ||
        s->cycle[original_scene].switch0 != s->flags.switches[0] ||
        s->cycle[original_scene].switch1 != s->flags.switches[1] ||
        s->cycle[room_scene].clearedRoom != s->flags.clearedRoom ||
        s->cycle[room_scene].collectible != s->flags.collectible[0]) {
        return false;
    }
    for (unsigned i = 0; i < ARRAY_COUNT(s->respawn); ++i) {
        const RespawnData* r = &s->respawn[i];
        // Opening_Init sets the unused transformation return points to 0xFF.
        const int unused_form = i >= RESPAWN_MODE_GORON && r->entrance == 0xff;
        if (unused_form) {
            continue;
        }
        const bool opening = r->entrance == (u16)ENTR_LOAD_OPENING;
        const s32 respawn_scene = !opening && entrance_valid(r->entrance) ? Entrance_GetSceneIdAbsolute(r->entrance) : -1;
        if (!position_valid(&r->pos) || (!opening && (respawn_scene < 0 || respawn_scene >= SCENE_MAX ||
            r->roomIndex >= scene_room_counts[respawn_scene]))) {
            if (recomp_get_config_u32("diagnostics")) {
                recomp_printf("[Save Anywhere] rejected respawn slot=%u entrance=%04x room=%d\n", i, r->entrance, r->roomIndex);
            }
            return false;
        }
    }
    if ((s->eventInf[EVENTINF_TRIGGER_DAYTELOP >> 4] & (1 << (EVENTINF_TRIGGER_DAYTELOP & 0xF))) ||
        (s->eventInf[EVENTINF_17 >> 4] & (1 << (EVENTINF_17 & 0xF))) ||
        (s->eventInf[EVENTINF_32 >> 4] & (1 << (EVENTINF_32 & 0xF))) ||
        (s->eventInf[EVENTINF_41 >> 4] & (1 << (EVENTINF_41 & 0xF))) ||
        !inventory_valid(&s->save.saveInfo.inventory, p)) {
        return false;
    }
    const ItemEquips* equips = &s->save.saveInfo.equips;
    if (((equips->equipment & gEquipMasks[EQUIP_TYPE_SWORD]) >> gEquipShifts[EQUIP_TYPE_SWORD]) >= EQUIP_VALUE_SWORD_MAX ||
        ((equips->equipment & gEquipMasks[EQUIP_TYPE_SHIELD]) >> gEquipShifts[EQUIP_TYPE_SHIELD]) >= EQUIP_VALUE_SHIELD_MAX) {
        return false;
    }
    for (unsigned form = 0; form < 4; ++form) {
        for (unsigned button = 0; button < 4; ++button) {
            const u8 item = equips->buttonItems[form][button];
            const u8 slot = equips->cButtonSlots[form][button];
            if (!equipped_item_valid(item, button) || (slot >= ARRAY_COUNT(s->save.saveInfo.inventory.items) && slot != SLOT_NONE)) {
                if (recomp_get_config_u32("diagnostics")) {
                    recomp_printf("[Save Anywhere] rejected equips form=%u button=%u item=%02x slot=%02x\n",
                                  form, button, item, slot);
                }
                return false;
            }
        }
    }
    return true;
}

int sa_identity(u8* out) {
    const SaveInfo* info = &gSaveContext.save.saveInfo;
    const char valid[] = "ZELDA3";
    if (gSaveContext.fileNum < 0 || gSaveContext.fileNum > 1 ||
        gSaveContext.gameMode != GAMEMODE_NORMAL) {
        return false;
    }
    for (unsigned i = 0; i < sizeof(valid) - 1; ++i) {
        if (info->playerData.newf[i] != valid[i]) {
            return false;
        }
    }
    out[0] = gSaveContext.fileNum;
    Lib_MemCpy(out + 1, (void*)info->playerData.playerName, 8);
    Lib_MemCpy(out + 9, (void*)info->lotteryCodes, 9);
    Lib_MemCpy(out + 18, (void*)info->spiderHouseMaskOrder, 6);
    Lib_MemCpy(out + 24, (void*)info->bomberCode, 5);
    return true;
}

int sa_find_floor(PlayState* play, Player* player, const Vec3f* point, const DynaPolyActor* support,
                  CollisionPoly** poly, float* height, s32* floor_bg) {
    Vec3f ray = *point;
    ray.y += 8.0f;
    *floor_bg = -1;
    *poly = NULL;
    *height = BgCheck_EntityRaycastFloor5(&play->colCtx, poly, floor_bg, &player->actor, &ray);
    if (*poly == NULL || *floor_bg != (support ? support->bgId : BGCHECK_SCENE) ||
        *height < point->y - 2.0f || *height > point->y + 0.25f) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] rejected floor scene=%d found=%d bg=%d ydiff_milli=%d\n",
                          play->sceneId, *poly != NULL, *floor_bg, *poly ? (s32)((*height - point->y) * 1000.0f) : 0);
        }
        return false;
    }
    WaterBox* water;
    f32 surface = point->y;
    if (!player->ageProperties || (WaterBox_GetSurface1(play, &play->colCtx, point->x, point->z, &surface, &water) &&
                                   surface > point->y + 0.25f)) {
        return false;
    }
    Vec3f bottom = *point;
    Vec3f result;
    CollisionPoly* obstruction;
    f32 ceiling;
    s32 bg;
    const int wall = BgCheck_EntitySphVsWall4(&play->colCtx, &result, &bottom, &bottom,
                                            player->ageProperties->wallCheckRadius, &obstruction,
                                            &bg, &player->actor, 26.8f);
    const int ceiling_hit = BgCheck_EntityCheckCeiling(&play->colCtx, &ceiling, &bottom,
                                                     player->ageProperties->ceilingCheckHeight, &obstruction,
                                                     &bg, &player->actor);
    if ((wall || ceiling_hit) && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] rejected clearance scene=%d wall=%d ceiling=%d\n", play->sceneId, wall, ceiling_hit);
    }
    return !wall && !ceiling_hit;
}

SaSafety sa_policy(PlayState* play, const char** reason) {
    Player* p = GET_PLAYER(play);
    if (gSaveContext.gameMode != GAMEMODE_NORMAL || p == NULL) {
        *reason = "Enter gameplay in an original save file.";
        return UNSUPPORTED;
    }
    if (!scene_supported(play->sceneId) || gSaveContext.sceneLayer != 0 ||
        !entrance_valid(gSaveContext.save.entrance) ||
        Entrance_GetSceneIdAbsolute(gSaveContext.save.entrance) != play->sceneId) {
        *reason = "This scene uses a special entrance, boss setup, or scripted room.";
        return UNSUPPORTED;
    }
    if (!play->state.running || play->transitionTrigger != TRANS_TRIGGER_OFF ||
        play->transitionMode != TRANS_MODE_OFF || play->roomCtx.status != 0 ||
        play->roomCtx.prevRoom.num >= 0 || play->roomCtx.curRoom.num < 0 ||
        gSaveContext.respawnFlag != 0 || play->sramCtx.status != 0) {
        *reason = "Waiting for the scene, room, or game save to finish.";
        return DEFERRED;
    }
    if (play->pauseCtx.state != PAUSE_STATE_OFF || play->msgCtx.msgMode != MSGMODE_NONE ||
        play->csCtx.state != CS_STATE_IDLE || Play_InCsMode(play) || play->actorCtx.isOverrideInputOn ||
        play->gameOverCtx.state != GAMEOVER_INACTIVE || gSaveContext.nextDayTime != NEXT_TIME_NONE ||
        gSaveContext.nextCutsceneIndex != 0xFFEF || gSaveContext.cutsceneTrigger ||
        CHECK_EVENTINF(EVENTINF_TRIGGER_DAYTELOP) || CHECK_EVENTINF(EVENTINF_17) || CHECK_EVENTINF(EVENTINF_32) ||
        CHECK_EVENTINF(EVENTINF_41)) {
        *reason = "Waiting for dialogue, pause, or a scripted sequence to finish.";
        return DEFERRED;
    }
    if (gSaveContext.minigameStatus != MINIGAME_STATUS_END ||
        gSaveContext.powderKegTimer || gSaveContext.magicState != MAGIC_STATE_IDLE ||
        gSaveContext.healthAccumulator || gSaveContext.rupeeAccumulator || gSaveContext.save.unk_06 ||
        gSaveContext.screenScaleFlag || gSaveContext.dogParams || gSaveContext.unk_1014 ||
        p->invincibilityTimer || p->isBurning || p->shockTimer) {
        *reason = "Waiting for a minigame, explosive, magic effect, or meter change.";
        return DEFERRED;
    }
    for (unsigned i = 0; i < TIMER_ID_MAX; ++i) {
        if (gSaveContext.timerStates[i] != TIMER_STATE_OFF) {
            *reason = "An active countdown needs to finish first.";
            return DEFERRED;
        }
    }
    for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
        if (gSaveContext.bottleTimerStates[i] != BOTTLE_TIMER_STATE_OFF &&
            (gSaveContext.bottleTimerStates[i] != BOTTLE_TIMER_STATE_COUNTING ||
             gSaveContext.bottleTimerCurTimes[i] < 12 || gSaveContext.bottleTimerCurTimes[i] > SECONDS_TO_TIMER(60) ||
             gSaveContext.save.saveInfo.inventory.items[SLOT_BOTTLE_1 + i] != ITEM_HOT_SPRING_WATER)) {
            *reason = "Waiting for bottle contents to finish changing.";
            return DEFERRED;
        }
    }
    if (p->transformation == PLAYER_FORM_FIERCE_DEITY ||
        p->transformation != gSaveContext.save.playerForm) {
        *reason = "This transformation cannot be reconstructed here.";
        return UNSUPPORTED;
    }
    const SaPlayerAction action = sa_player_action(p);
    const s32 bg = p->actor.floorBgId;
    const DynaPolyActor* support = bg >= 0 && bg < BG_ACTOR_MAX ? DynaPoly_GetActor(&play->colCtx, bg) : NULL;
    const bool floor_supported = bg == BGCHECK_SCENE ||
        (support && (support->actor.id == ACTOR_OBJ_OSHIHIKI || support->actor.id == ACTOR_OBJ_SWITCH));
    if (!(p->actor.bgCheckFlags & BGCHECKFLAG_GROUND) || !floor_supported ||
        (p->actor.bgCheckFlags & BGCHECKFLAG_WATER) || p->heldActor || p->rideActor || p->lockOnActor ||
        p->actor.parent || p->meleeWeaponState || action == SA_PLAYER_LEGACY ||
        p->actor.velocity.y > 0.0f || gSaveContext.save.saveInfo.playerData.health <= 0 ||
        p->actor.init != NULL || p->actor.update == NULL) {
        *reason = "Stand still on solid ground and end the current interaction.";
        return DEFERRED;
    }
    *reason = action == SA_PLAYER_MOVE
        ? "Ready to save your position, progress and grounded movement."
        : "Ready to save your position and progress.";
    return SAFE_WITH_LIMITATIONS;
}

void sa_capture(PlayState* play, SaCheckpoint* s) {
    const Player* p = GET_PLAYER(play);
    s->save = gSaveContext.save;
    s->scene = play->sceneId;
    s->room = play->roomCtx.curRoom.num;
    s->rooms = play->numRooms;
    s->spawn = play->curSpawn;
    s->position = p->actor.world.pos;
    s->shapeRotation = p->actor.shape.rot;
    s->worldRotation = p->actor.world.rot;
    s->yaw = p->currentYaw;
    s->player_action = sa_player_action(p);
    s->on_foot_movement = s->player_action == SA_PLAYER_MOVE;
    if (s->on_foot_movement) {
        s->previous_position = p->actor.prevPos;
        s->velocity = p->actor.velocity;
        s->linear_velocity = p->linearVelocity;
        s->actor_speed = p->actor.speed;
    }
    s->timeSpeed = R_TIME_SPEED;
    s->skyboxTime = gSaveContext.skyboxTime;
    s->environment_saved = true;
    s->weather_mode = gWeatherMode;
    s->scene_time_speed = play->envCtx.sceneTimeSpeed;
    // The pinned LCG's multiplier is invertible modulo 2^32. Peek without changing
    // the next value consumed by gameplay, and avoid referencing an unexported variable.
    const u32 inverse = 4276115653u;
    _Static_assert((u32)(RAND_MULTIPLIER * 4276115653u) == 1, "The RNG inverse must match the pinned game");
    s->rng = (Rand_Next() - RAND_INCREMENT) * inverse;
    Rand_Seed(s->rng);
    s->magicCapacity = gSaveContext.magicCapacity;
    s->jinx = gSaveContext.jinxTimer;
    for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
        s->bottle_centiseconds[i] = gSaveContext.bottleTimerStates[i] == BOTTLE_TIMER_STATE_COUNTING ?
                                    gSaveContext.bottleTimerCurTimes[i] : 0;
    }
    s->dogIsLost = gSaveContext.dogIsLost;
    s->flags = play->actorCtx.sceneFlags;
    Lib_MemCpy(s->cycle, gSaveContext.cycleSceneFlags, sizeof(s->cycle));
    Lib_MemCpy(s->respawn, gSaveContext.respawn, sizeof(s->respawn));
    Lib_MemCpy(s->eventInf, gSaveContext.eventInf, sizeof(s->eventInf));
    Lib_MemCpy(s->picto, gSaveContext.pictoPhotoI5, sizeof(s->picto));
    Lib_MemCpy(s->masksOnMoon, gSaveContext.masksGivenOnMoon, sizeof(s->masksOnMoon));

    const s16 original = Play_GetOriginalSceneId(s->scene);
    s->cycle[original].chest = s->flags.chest;
    s->cycle[original].switch0 = s->flags.switches[0];
    s->cycle[original].switch1 = s->flags.switches[1];
    const s16 room_flags = s->scene == SCENE_INISIE_R ? s->scene : original;
    s->cycle[room_flags].clearedRoom = s->flags.clearedRoom;
    s->cycle[room_flags].collectible = s->flags.collectible[0];
}

void sa_restore_core(const SaCheckpoint* s) {
    Save* live = &gSaveContext.save;
    const Save* saved = &s->save;
    SaveInfo* info = &live->saveInfo;
    const SaveInfo* source = &saved->saveInfo;
    /* Apply the fields carried by the checkpoint. File identity, save type,
     * checksum and unmapped fields keep their live values. Stock save routines
     * choose the record type and recompute its checksum when saving. */
#define RESTORE_FIELD(field) live->field = saved->field
#define RESTORE_INFO(field) Lib_MemCpy(&info->field, (void*)&source->field, sizeof(info->field))
#define RESTORE_PLAYER(field) RESTORE_INFO(playerData.field)
    RESTORE_FIELD(entrance);
    RESTORE_FIELD(equippedMask);
    RESTORE_FIELD(isFirstCycle);
    RESTORE_FIELD(linkAge);
    RESTORE_FIELD(time);
    RESTORE_FIELD(owlWarpId);
    RESTORE_FIELD(isNight);
    RESTORE_FIELD(timeSpeedOffset);
    RESTORE_FIELD(day);
    RESTORE_FIELD(eventDayCount);
    RESTORE_FIELD(playerForm);
    RESTORE_FIELD(snowheadCleared);
    RESTORE_FIELD(hasTatl);
    RESTORE_PLAYER(threeDayResetCount);
    RESTORE_PLAYER(healthCapacity);
    RESTORE_PLAYER(health);
    RESTORE_PLAYER(magicLevel);
    RESTORE_PLAYER(magic);
    RESTORE_PLAYER(rupees);
    RESTORE_PLAYER(swordHealth);
    RESTORE_PLAYER(tatlTimer);
    RESTORE_PLAYER(isMagicAcquired);
    RESTORE_PLAYER(isDoubleMagicAcquired);
    RESTORE_PLAYER(doubleDefense);
    RESTORE_PLAYER(unk_1F);
    RESTORE_PLAYER(owlWarpId);
    RESTORE_PLAYER(owlActivationFlags);
    RESTORE_PLAYER(unk_24);
    RESTORE_PLAYER(savedSceneId);
    RESTORE_INFO(equips.buttonItems);
    RESTORE_INFO(equips.cButtonSlots);
    RESTORE_INFO(equips.equipment);
    RESTORE_INFO(inventory.items);
    RESTORE_INFO(inventory.ammo);
    RESTORE_INFO(inventory.upgrades);
    RESTORE_INFO(inventory.questItems);
    RESTORE_INFO(inventory.dungeonItems);
    RESTORE_INFO(inventory.dungeonKeys);
    RESTORE_INFO(inventory.defenseHearts);
    RESTORE_INFO(inventory.strayFairies);
    RESTORE_INFO(inventory.dekuPlaygroundPlayerName);
    RESTORE_INFO(permanentSceneFlags);
    RESTORE_INFO(weekEventReg);
    RESTORE_INFO(regionsVisited);
    RESTORE_INFO(worldMapCloudVisibility);
    RESTORE_INFO(scenesVisible);
    RESTORE_INFO(skullTokenCount);
    RESTORE_INFO(stolenItems);
    RESTORE_INFO(unk_EA0);
    RESTORE_INFO(unk_E64);
    RESTORE_INFO(unk_EA8);
    RESTORE_INFO(dekuPlaygroundHighScores);
    RESTORE_INFO(highScores);
    RESTORE_INFO(unk_F40);
    RESTORE_INFO(scarecrowSpawnSongSet);
    RESTORE_INFO(scarecrowSpawnSong);
    RESTORE_INFO(bombersCaughtNum);
    RESTORE_INFO(bombersCaughtOrder);
    RESTORE_INFO(horseData.sceneId);
    RESTORE_INFO(horseData.pos);
    RESTORE_INFO(horseData.yaw);
    RESTORE_INFO(pictoFlags0);
    RESTORE_INFO(pictoFlags1);
#undef RESTORE_PLAYER
#undef RESTORE_INFO
#undef RESTORE_FIELD
    gSaveContext.skyboxTime = s->skyboxTime;
    gSaveContext.magicCapacity = s->magicCapacity;
    gSaveContext.jinxTimer = s->jinx;
    gSaveContext.dogIsLost = s->dogIsLost;
    Lib_MemCpy(gSaveContext.cycleSceneFlags, (void*)s->cycle, sizeof(s->cycle));
    Lib_MemCpy(gSaveContext.eventInf, (void*)s->eventInf, sizeof(s->eventInf));
    Lib_MemCpy(gSaveContext.pictoPhotoI5, (void*)s->picto, sizeof(s->picto));
    Lib_MemCpy(gSaveContext.masksGivenOnMoon, (void*)s->masksOnMoon, sizeof(s->masksOnMoon));
}

void sa_restore_flags(PlayState* play, const SaCheckpoint* s) {
    play->actorCtx.sceneFlags = s->flags;
}

void sa_restore_bottles(const SaCheckpoint* s) {
    const OSTime now = osGetTime();
    sIsBottleTimerPaused = false;
    for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
        const unsigned remaining = s->bottle_centiseconds[i];
        gSaveContext.bottleTimerStates[i] = remaining ? BOTTLE_TIMER_STATE_COUNTING : BOTTLE_TIMER_STATE_OFF;
        gSaveContext.bottleTimerCurTimes[i] = remaining;
        gSaveContext.bottleTimerTimeLimits[i] = remaining;
        gSaveContext.bottleTimerStartOsTimes[i] = remaining ? now : 0;
        gSaveContext.bottleTimerPausedOsTimes[i] = 0;
    }
}

const char* sa_scene_name(s16 scene) {
    switch (scene) {
        case SCENE_TOWN: return "East Clock Town";
        case SCENE_ICHIBA: return "West Clock Town";
        case SCENE_BACKTOWN: return "North Clock Town";
        case SCENE_CLOCKTOWER: return "South Clock Town";
        case SCENE_ALLEY: return "Laundry Pool";
        case SCENE_00KEIKOKU: return "Termina Field";
        case SCENE_20SICHITAI:
        case SCENE_20SICHITAI2: return "Southern Swamp";
        case SCENE_21MITURINMAE: return "Woodfall";
        case SCENE_MITURIN: return "Woodfall Temple";
        case SCENE_HAKUGIN: return "Snowhead Temple";
        case SCENE_12HAKUGINMAE: return "Snowhead";
        case SCENE_SEA: return "Great Bay Temple";
        case SCENE_30GYOSON: return "Great Bay Coast";
        case SCENE_IKANA: return "Ikana Canyon";
        case SCENE_INISIE_N: return "Stone Tower Temple";
        case SCENE_INISIE_R: return "Inverted Stone Tower Temple";
        default: return "Termina";
    }
}
