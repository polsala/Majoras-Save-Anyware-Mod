// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "modding.h"
#include "recompconfig.h"
#include "recomputils.h"
#ifndef SA_PRODUCTION_ABI
#include "overlays/actors/ovl_En_Box/z_en_box.h"

/* gameplay_keep.xml declares DOOR_LIMB_NONE followed by four limbs. */
enum { DOOR_LIMB_MAX = 5 };
#include "overlays/actors/ovl_En_Door/z_en_door.h"
#include "overlays/actors/ovl_Door_Shutter/z_door_shutter.h"
#include "overlays/actors/ovl_Obj_Oshihiki/z_obj_oshihiki.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/actors/ovl_Bg_F40_Flift/z_bg_f40_flift.h"
#endif

void EnBox_ClipToGround(EnBox* chest, PlayState* play);
void EnBox_WaitOpen(EnBox* chest, PlayState* play);
void EnBox_Open(EnBox* chest, PlayState* play);
void func_80866A5C(EnDoor* door, PlayState* play);
void func_80866B20(EnDoor* door, PlayState* play);
void DoorShutter_SetupType(DoorShutter* door, PlayState* play);
void func_808A1090(DoorShutter* door, PlayState* play);
void func_808A0F88(DoorShutter* door, PlayState* play);
void func_808A1080(DoorShutter* door, PlayState* play);
void func_808A1548(DoorShutter* door, PlayState* play);
void func_808A1618(DoorShutter* door, PlayState* play);
void ObjOshihiki_OnScene(ObjOshihiki* block, PlayState* play);
void ObjOshihiki_SetupOnScene(ObjOshihiki* block, PlayState* play);
void ObjOshihiki_SetGround(ObjOshihiki* block, PlayState* play);
void Actor_SpawnSetupActors(PlayState* play, ActorContext* ctx);
void func_800A640C(EnItem00* item, PlayState* play);
void ObjSwitch_FloorSwitchUp(ObjSwitch* actor, PlayState* play);
void ObjSwitch_FloorSwitchDown(ObjSwitch* actor, PlayState* play);
void ObjSwitch_LargeFloorSwitchUp(ObjSwitch* actor, PlayState* play);
void ObjSwitch_LargeFloorSwitchDown(ObjSwitch* actor, PlayState* play);
void ObjSwitch_FloorSwitchRiseUp(ObjSwitch* actor, PlayState* play);
void ObjSwitch_LargeFloorSwitchRiseUp(ObjSwitch* actor, PlayState* play);
void ObjSwitch_FloorSwitchRiseUpInit(ObjSwitch* actor);
void ObjSwitch_LargeFloorSwitchRiseUpInit(ObjSwitch* actor);
void ObjSwitch_TryPlayCutscene(ObjSwitch* actor, PlayState* play);
void ObjSwitch_EyeSwitchOpen(ObjSwitch* actor, PlayState* play);
void ObjSwitch_EyeSwitchClosed(ObjSwitch* actor, PlayState* play);
void ObjSwitch_CrystalSwitchOff(ObjSwitch* actor, PlayState* play);
void ObjSwitch_CrystalSwitchOn(ObjSwitch* actor, PlayState* play);
void func_808D75F0(BgF40Flift* actor, PlayState* play);
void func_808D7714(BgF40Flift* actor, PlayState* play);

typedef struct Placement {
    Actor* instance;
    s8 room;
    SaActorRecord key;
} Placement;

/* Transient association only. SetupActorList stores the original placement even when
 * the actor changes its home position. Transition doors carry their list index. */
static Placement placements[255];
static bool placement_overflow;
static PlayState* cleared_spawn;
static struct {
    const ActorEntry* entry;
    PlayState* play;
    unsigned depth;
    unsigned ordinal;
    u32 clear_bit;
} spawning;

static bool suppressible_entry(const ActorEntry* entry) {
    /* Actor setup values in z_en_firefly.h. Invisible lens variants are excluded. */
    enum { FIRE_KEESE = 0, NORMAL_KEESE_FLY = 2, NORMAL_KEESE_PERCH = 3, ICE_KEESE = 4 };
    const s16 id = entry->id & 0x1fff;
    return (id == ACTOR_EN_DEKUBABA && entry->params == 0) ||
           (id == ACTOR_EN_FIREFLY && (entry->params == FIRE_KEESE || entry->params == NORMAL_KEESE_FLY ||
                                       entry->params == NORMAL_KEESE_PERCH || entry->params == ICE_KEESE));
}

static SaActorRecord setup_key(unsigned ordinal, const ActorEntry* entry) {
    return (SaActorRecord){
        .origin = SA_ACTOR_SETUP, .ordinal = ordinal, .id = entry->id & 0x1fff, .params = entry->params,
        .placement = entry->pos, .rotation = entry->rot,
    };
}

RECOMP_HOOK("Actor_SpawnEntry")
void sa_actor_entry_begin(ActorContext* ctx, ActorEntry* entry, PlayState* play) {
    if (spawning.depth++ != 0 || ctx != &play->actorCtx || !play->setupActorList || play->numSetupActors <= 0) {
        return;
    }
    const uintptr_t base = (uintptr_t)play->setupActorList;
    const uintptr_t address = (uintptr_t)entry;
    if (address < base || address - base >= (unsigned)play->numSetupActors * sizeof(*entry) ||
        (address - base) % sizeof(*entry)) {
        return;
    }
    if (cleared_spawn == play && suppressible_entry(entry)) {
        /* These fixed enemies have no child or room script at startup. Let the
         * stock permanent-clear spawn gate skip this entry in a temp-clear room. */
        spawning.clear_bit = 1u << play->roomCtx.curRoom.num;
        ctx->sceneFlags.clearedRoom |= spawning.clear_bit;
    }
    if (!sa_setup_actor(entry->id & 0x1fff)) return;
    spawning.ordinal = (address - base) / sizeof(*entry);
    spawning.entry = entry;
    spawning.play = play;
}

RECOMP_HOOK_RETURN("Actor_SpawnEntry")
void sa_actor_entry_end(void) {
    if (spawning.depth && --spawning.depth == 0) {
        if (spawning.clear_bit) cleared_spawn->actorCtx.sceneFlags.clearedRoom &= ~spawning.clear_bit;
        spawning.clear_bit = 0;
        spawning.entry = NULL;
        spawning.play = NULL;
    }
}

RECOMP_HOOK("Actor_AddToCategory")
void sa_actor_placement(ActorContext* ctx, Actor* actor, u8 category) {
    const ActorEntry* entry = spawning.entry;
    if (spawning.depth != 1 || !entry || ctx != &spawning.play->actorCtx || actor->parent ||
        actor->id != (entry->id & 0x1fff) || (u16)actor->params != (u16)entry->params || spawning.ordinal >= 256) {
        return;
    }
    spawning.entry = NULL;
    for (unsigned i = 0; i < ARRAY_COUNT(placements); ++i) {
        Placement* placement = &placements[i];
        if (!placement->instance) {
            placement->instance = actor;
            placement->room = spawning.play->roomCtx.curRoom.num;
            placement->key = setup_key(spawning.ordinal, entry);
            return;
        }
    }
    placement_overflow = true;
}

RECOMP_HOOK("Actor_Delete")
void sa_actor_disassociate(ActorContext* ctx, Actor* actor, PlayState* play) {
    if (!sa_setup_actor(actor->id)) {
        return;
    }
    for (unsigned i = 0; i < ARRAY_COUNT(placements); ++i) {
        if (placements[i].instance == actor) {
            placements[i].instance = NULL;
            break;
        }
    }
}

RECOMP_CALLBACK("*", recomp_on_play_init)
void sa_actor_reset(PlayState* play) {
    bzero(placements, sizeof(placements));
    bzero(&spawning, sizeof(spawning));
    placement_overflow = false;
    cleared_spawn = NULL;
}

static int actor_key(PlayState* play, const Actor* actor, SaActorRecord* record) {
    if (actor->id == ACTOR_DOOR_SHUTTER ||
        (actor->id == ACTOR_EN_DOOR && ENDOOR_GET_TYPE(actor) != ENDOOR_TYPE_7)) {
        const unsigned ordinal = DOOR_GET_TRANSITION_ID(actor);
        if (ordinal >= play->doorCtx.numTransitionActors || !play->doorCtx.transitionActorList) {
            return false;
        }
        const TransitionActorEntry* entry = &play->doorCtx.transitionActorList[ordinal];
        const int id = entry->id < 0 ? -entry->id : entry->id;
        if (id != actor->id || (entry->params & 0x3ff) != (actor->params & 0x3ff) ||
            (entry->sides[0].room != play->roomCtx.curRoom.num && entry->sides[1].room != play->roomCtx.curRoom.num)) {
            return false;
        }
        *record = (SaActorRecord){
            .origin = SA_ACTOR_TRANSITION, .ordinal = ordinal, .id = id, .params = entry->params & 0x3ff,
            .placement = entry->pos, .rotation = { 0, entry->rotY, 0 },
        };
        return true;
    }
    if (sa_setup_actor(actor->id)) {
        for (unsigned i = 0; i < ARRAY_COUNT(placements); ++i) {
            if (placements[i].instance == actor && placements[i].room == play->roomCtx.curRoom.num) {
                *record = placements[i].key;
                return true;
            }
        }
    }
    return false;
}

static bool solid(PlayState* play, const DynaPolyActor* dyna) {
    const s32 id = dyna->bgId;
    return id >= 0 && id < BG_ACTOR_MAX && DynaPoly_GetActor(&play->colCtx, id) == dyna &&
           (play->colCtx.dyna.bgActorFlags[id] & (BGACTOR_IN_USE | BGACTOR_COLLISION_DISABLED)) == BGACTOR_IN_USE;
}

static int shutter_state(const DoorShutter* door) {
    if (door->slidingDoor.unk_15C) return 0;
    if (door->actionFunc == func_808A1090) return SA_ACTOR_SHUTTER_FREE;
    if (door->actionFunc == func_808A0F88) return SA_ACTOR_SHUTTER_CLEAR;
    if (door->actionFunc == func_808A1080) return SA_ACTOR_SHUTTER_LOCKED;
    if (door->actionFunc == func_808A1548) return SA_ACTOR_SHUTTER_SWITCH_OFF;
    if (door->actionFunc == func_808A1618) return SA_ACTOR_SHUTTER_SWITCH_ON;
    return 0;
}

static bool supported_item(u16 params) {
    const unsigned subtype = params & 0xff;
    return (params & 0x7f00) && !(params & 0x8000) && (subtype == ITEM00_SMALL_KEY || subtype <= ITEM00_RUPEE_RED);
}

static bool projectile_switch(unsigned type) {
    return type == OBJSWITCH_TYPE_EYE || type == OBJSWITCH_TYPE_CRYSTAL || type == OBJSWITCH_TYPE_CRYSTAL_TARGETABLE;
}

static bool projectile_switch_state(const ObjSwitch* actor, bool set, SaActorRecord* record) {
    const unsigned type = OBJ_SWITCH_GET_TYPE(&actor->dyna.actor);
    const unsigned subtype = OBJ_SWITCH_GET_SUBTYPE(&actor->dyna.actor);
    if (subtype != OBJSWITCH_SUBTYPE_ONCE && subtype != OBJSWITCH_SUBTYPE_TOGGLE &&
        (type == OBJSWITCH_TYPE_EYE || subtype != OBJSWITCH_SUBTYPE_SYNC)) {
        return false;
    }
    if (type == OBJSWITCH_TYPE_EYE) {
        const ColliderTris* collider = &actor->colliderTris;
        if (actor->actionFunc != (set ? ObjSwitch_EyeSwitchClosed : ObjSwitch_EyeSwitchOpen) ||
            actor->eyeTexIndex != (set ? 3 : 0) || collider->count != 2 ||
            collider->base.actor != &actor->dyna.actor || collider->base.shape != COLSHAPE_TRIS ||
            (collider->base.acFlags & (AC_ON | AC_TYPE_PLAYER | AC_HIT)) != (AC_ON | AC_TYPE_PLAYER) ||
            (actor->collisionFlags & AC_HIT)) {
            return false;
        }
    } else {
        const ColliderJntSph* collider = &actor->colliderJntSph;
        const s16 timer = actor->disableCrystalSwitchTimer;
        const u8 color = set ? 255 : 0;
        if (actor->actionFunc != (set ? ObjSwitch_CrystalSwitchOn : ObjSwitch_CrystalSwitchOff) ||
            timer < 0 || timer > 10 || actor->color.r != color || actor->color.g != color || actor->color.b != color ||
            collider->count != 1 || collider->base.actor != &actor->dyna.actor || collider->base.shape != COLSHAPE_JNTSPH ||
            collider->base.colType != (timer ? COLTYPE_NONE : COLTYPE_METAL) ||
            (collider->base.acFlags & (AC_ON | AC_TYPE_PLAYER | AC_HIT)) != (AC_ON | AC_TYPE_PLAYER) ||
            !(collider->base.ocFlags1 & OC1_ON) || (actor->collisionFlags & AC_HIT)) {
            return false;
        }
        record->detail = timer;
    }
    record->state = set ? SA_ACTOR_SWITCH_DOWN : SA_ACTOR_SWITCH_UP;
    return true;
}

static int actor_state(PlayState* play, Actor* actor, SaActorRecord* record) {
    if (actor->init || !actor->update || (actor->parent && actor->id != ACTOR_EN_DOOR && actor->id != ACTOR_EN_BOX)) {
        return false;
    }
    switch (actor->id) {
        case ACTOR_EN_BOX: {
            const EnBox* chest = (const EnBox*)actor;
            const bool opened = Flags_GetTreasure(play, ENBOX_GET_CHEST_FLAG(actor)) || chest->getItemId == GI_NONE;
            if ((chest->type != ENBOX_TYPE_BIG && chest->type != ENBOX_TYPE_BIG_ORNATE && chest->type != ENBOX_TYPE_SMALL) ||
                chest->getItemId == GI_STRAY_FAIRY || !solid(play, &chest->dyna) || chest->alpha != 255 ||
                (opened && (chest->actionFunc != EnBox_Open || chest->skelAnime.curFrame < chest->skelAnime.endFrame ||
                            (chest->getItemId == GI_ICE_TRAP && chest->iceSmokeTimer < 100))) ||
                (!opened && (chest->actionFunc != EnBox_WaitOpen || chest->unk_1EC != 0))) {
                return false;
            }
            if (actor->parent) {
                const Player* player = GET_PLAYER(play);
                /* The stock reward action sets parent without making the chest held. */
                if (!opened || !player || actor->parent != &player->actor ||
                    player->actor.child == actor || player->heldActor == actor) return false;
                record->detail = SA_CHEST_PLAYER_PARENT;
            }
            record->state = opened ? SA_ACTOR_CHEST_OPEN : SA_ACTOR_CHEST_CLOSED;
            break;
        }
        case ACTOR_EN_DOOR: {
            const EnDoor* door = (const EnDoor*)actor;
            if ((door->doorType != ENDOOR_TYPE_0 && door->doorType != ENDOOR_TYPE_1 && door->doorType != ENDOOR_TYPE_7) ||
                (door->doorType == ENDOOR_TYPE_7 && (door->switchFlag != 0 || !solid(play, &door->knobDoor.dyna))) ||
                door->actionFunc != func_80866B20 || door->openTimer || door->knobDoor.playOpenAnim ||
                actor->world.rot.y != 0) {
                return false;
            }
            record->state = SA_ACTOR_DOOR_READY;
            record->detail = door->unk_1A6;
            break;
        }
        case ACTOR_DOOR_SHUTTER: {
            const DoorShutter* door = (const DoorShutter*)actor;
            if (door->unk_163 == 7 || actor->world.pos.y != actor->home.pos.y || !shutter_state(door)) {
                return false;
            }
            record->state = shutter_state(door);
            record->detail = door->unk_166;
            break;
        }
        case ACTOR_OBJ_OSHIHIKI: {
            const ObjOshihiki* block = (const ObjOshihiki*)actor;
            if (block->actionFunc != ObjOshihiki_OnScene || !solid(play, &block->dyna) || block->blockUnder ||
                actor->world.pos.x != actor->home.pos.x || actor->world.pos.z != actor->home.pos.z || block->cantMove) {
                return false;
            }
            record->state = SA_ACTOR_BLOCK_RESTING;
            record->detail = block->timer;
            break;
        }
        case ACTOR_EN_ITEM00: {
            const EnItem00* item = (const EnItem00*)actor;
            if (!supported_item(record->params) || item->actionFunc != func_800A640C || item->unk152 != -1 ||
                actor->gravity != 0.0f || item->collectibleFlag != (record->params >> 8) ||
                Flags_GetCollectible(play, item->collectibleFlag)) {
                return false;
            }
            record->state = SA_ACTOR_ITEM_AVAILABLE;
            break;
        }
        case ACTOR_OBJ_SWITCH: {
            const ObjSwitch* floor = (const ObjSwitch*)actor;
            const unsigned type = OBJ_SWITCH_GET_TYPE(actor);
            const unsigned subtype = OBJ_SWITCH_GET_SUBTYPE(actor);
            if ((record->params & 0x80) || OBJ_SWITCH_IS_FROZEN(actor) ||
                floor->isPlayingCutscene || floor->floorSwitchPlayerSnapState) {
                return false;
            }
            const bool set = Flags_GetSwitch(play, OBJ_SWITCH_GET_SWITCH_FLAG(actor)) != 0;
            if (projectile_switch(type)) {
                if (!projectile_switch_state(floor, set, record)) return false;
                break;
            }
            if ((type != OBJSWITCH_TYPE_FLOOR && type != OBJSWITCH_TYPE_FLOOR_LARGE) || !solid(play, &floor->dyna)) {
                return false;
            }
            const bool down = (floor->actionFunc == ObjSwitch_FloorSwitchDown ||
                               floor->actionFunc == ObjSwitch_LargeFloorSwitchDown);
            const bool up = (floor->actionFunc == ObjSwitch_FloorSwitchUp ||
                             floor->actionFunc == ObjSwitch_LargeFloorSwitchUp);
            if ((!down && !up) || down != (subtype == OBJSWITCH_SUBTYPE_RESET_INVERTED ? !set : set)) {
                return false;
            }
            record->state = down ? SA_ACTOR_SWITCH_DOWN : SA_ACTOR_SWITCH_UP;
            if (down && (subtype == OBJSWITCH_SUBTYPE_RESET || subtype == OBJSWITCH_SUBTYPE_RESET_INVERTED)) {
                // A zero timer can release the switch during verification. Capture a later settled frame.
                if (floor->floorSwitchReleaseTimer <= 0 || floor->floorSwitchReleaseTimer > 6) {
                    return false;
                }
                record->detail = floor->floorSwitchReleaseTimer;
            }
            break;
        }
        case ACTOR_BG_F40_FLIFT: {
            const BgF40Flift* lift = (const BgF40Flift*)actor;
            if (!solid(play, &lift->dyna) || (actor->params != 1 && actor->params != -1) ||
                (lift->actionFunc != func_808D75F0 && lift->actionFunc != func_808D7714) ||
                lift->timer < 0 || lift->timer > (lift->actionFunc == func_808D75F0 ? 48 : 96)) {
                return false;
            }
            record->state = lift->actionFunc == func_808D75F0 ? SA_ACTOR_LIFT_WAIT : SA_ACTOR_LIFT_TRAVEL;
            record->detail = lift->timer | (actor->params < 0 ? SA_LIFT_DOWN : 0);
            break;
        }
        default:
            return false;
    }
    record->position = actor->world.pos;
    return true;
}

static unsigned omission(const Actor* actor) {
    if (actor->id == ACTOR_OBJ_OSHIHIKI) return SA_WORLD_PUZZLES_REBUILD;
    if (actor->id == ACTOR_EN_WF) return SA_WORLD_COMBAT_REBUILD;
    switch (actor->category) {
        case ACTORCAT_PLAYER: return 0;
        case ACTORCAT_BG:
        case ACTORCAT_SWITCH:
        case ACTORCAT_CHEST:
        case ACTORCAT_DOOR: return SA_WORLD_PUZZLES_REBUILD;
        case ACTORCAT_ENEMY:
        case ACTORCAT_BOSS: return SA_WORLD_COMBAT_REBUILD;
        case ACTORCAT_NPC: return actor->id == ACTOR_EN_ELF ? 0 : SA_WORLD_NPCS_REBUILD;
        default: return SA_WORLD_OTHER_REBUILD;
    }
}

static unsigned key(const SaActorRecord* record) {
    return (unsigned)record->origin * 256 + record->ordinal;
}

static void report_actor(PlayState* play, const SaActorRecord* record, const char* reason) {
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] actor scene=%d room=%d id=%04x placement=%u:%u state=%u detail=%u: %s\n",
                      play->sceneId, play->roomCtx.curRoom.num, record->id, record->origin,
                      record->ordinal, record->state, record->detail, reason);
    }
}

static int insert_actor(SaWorld* world, const SaActorRecord* record) {
    if (world->count == SA_ACTOR_CAPACITY) {
        return false;
    }
    unsigned index = world->count;
    while (index && key(&world->records[index - 1]) > key(record)) {
        world->records[index] = world->records[index - 1];
        --index;
    }
    if (index && key(&world->records[index - 1]) == key(record)) return false;
    world->records[index] = *record;
    ++world->count;
    return true;
}

static int live_room_enemies(PlayState* play) {
    const s32 room = play->roomCtx.curRoom.num;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_ENEMY].first; actor; actor = actor->next) {
        if (actor->room == room && actor->update && actor->id != ACTOR_BOSS_05) return true;
    }
    /* A Wolfos starts as a prop, can own an ice actor, and enters ENEMY only
     * when it emerges. Its presence still prevents proving a defeated group. */
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_PROP].first; actor; actor = actor->next) {
        if (actor->room == room && actor->update && actor->id == ACTOR_EN_WF) return true;
    }
    return false;
}

int sa_world_capture(PlayState* play, SaWorld* world) {
    if (placement_overflow) return false;
    world->present = true;
    world->count = 0;
    world->coverage = SA_WORLD_IDENTITIES;
    for (unsigned i = 0; i < ACTORCAT_MAX; ++i) {
        for (Actor* actor = play->actorCtx.actorLists[i].first; actor; actor = actor->next) {
            SaActorRecord record = {0};
            if (!actor->update) {
                continue;
            }
            if (!actor_key(play, actor, &record)) {
                world->coverage |= omission(actor);
                continue;
            }
            if (!actor_state(play, actor, &record)) {
                world->coverage |= sa_actor_rebuild_flag(record.id);
                record.state = SA_ACTOR_REBUILT;
                record.detail = 0;
                record.position = (Vec3f){record.placement.x, record.placement.y, record.placement.z};
            }
            if (!insert_actor(world, &record)) return false;
        }
    }
    const unsigned count = play->numSetupActors < 0 ? -play->numSetupActors : 0;
    for (unsigned i = 0; i < count && i < 256; ++i) {
        const ActorEntry* entry = &play->setupActorList[i];
        const unsigned half_days = ((entry->rot.x & 7) << 7) | (entry->rot.z & 0x7f);
        if ((entry->id & 0x1fff) == ACTOR_EN_ITEM00 && supported_item(entry->params) &&
            (!half_days || (half_days & play->actorCtx.halfDaysBit)) && Flags_GetCollectible(play, (entry->params >> 8) & 0x7f)) {
            SaActorRecord record = setup_key(i, entry);
            record.state = SA_ACTOR_ITEM_TAKEN;
            record.position = (Vec3f){entry->pos.x, entry->pos.y, entry->pos.z};
            if (!insert_actor(world, &record)) return false;
        }
    }
    const s32 room = play->roomCtx.curRoom.num;
    if (room >= 0 && room < 32 && (Flags_GetClear(play, room) || Flags_GetClearTemp(play, room)) &&
        !live_room_enemies(play)) {
        world->coverage |= SA_WORLD_ROOM_CLEARED;
    }
    return sa_world_valid(world);
}

static bool same_placement(const SaActorRecord* a, const SaActorRecord* b) {
    return key(a) == key(b) && a->id == b->id && a->params == b->params &&
           a->placement.x == b->placement.x && a->placement.y == b->placement.y && a->placement.z == b->placement.z &&
           a->rotation.x == b->rotation.x && a->rotation.y == b->rotation.y && a->rotation.z == b->rotation.z;
}

static const SaActorRecord* record_by_key(const SaWorld* world, unsigned identity) {
    unsigned first = 0;
    unsigned end = world->count;
    while (first < end) {
        const unsigned mid = first + (end - first) / 2;
        if (key(&world->records[mid]) < identity) first = mid + 1;
        else end = mid;
    }
    return first < world->count && key(&world->records[first]) == identity ? &world->records[first] : NULL;
}

static bool original_placement(PlayState* play, const SaActorRecord* record) {
    SaActorRecord original;
    if (record->origin == SA_ACTOR_SETUP) {
        const unsigned count = play->numSetupActors < 0 ? -play->numSetupActors : 0;
        if (!play->setupActorList || record->ordinal >= count) return false;
        original = setup_key(record->ordinal, &play->setupActorList[record->ordinal]);
    } else {
        if (!play->doorCtx.transitionActorList || record->ordinal >= play->doorCtx.numTransitionActors) return false;
        const TransitionActorEntry* entry = &play->doorCtx.transitionActorList[record->ordinal];
        const int room = play->roomCtx.curRoom.num;
        if (entry->sides[0].room != room && entry->sides[1].room != room) return false;
        original = (SaActorRecord){
            .origin = SA_ACTOR_TRANSITION, .ordinal = record->ordinal,
            .id = entry->id < 0 ? -entry->id : entry->id, .params = entry->params & 0x3ff,
            .placement = entry->pos, .rotation = { 0, entry->rotY, 0 },
        };
    }
    return same_placement(&original, record);
}

static bool verify_live_actors(PlayState* play, const SaWorld* world) {
    u32 seen[16];
    bzero(seen, sizeof(seen));
    for (unsigned i = 0; i < ACTORCAT_MAX; ++i) {
        for (Actor* actor = play->actorCtx.actorLists[i].first; actor; actor = actor->next) {
            SaActorRecord live;
            if (!actor->update || !actor_key(play, actor, &live)) continue;
            const unsigned identity = key(&live);
            const unsigned word = identity / 32;
            const u32 bit = 1u << (identity % 32);
            if (seen[word] & bit) {
                report_actor(play, &live, "duplicate placement");
                return false;
            }
            seen[word] |= bit;
            const SaActorRecord* expected = record_by_key(world, identity);
            const unsigned older_omission = actor->id == ACTOR_OBJ_OSHIHIKI ? SA_WORLD_OTHER_REBUILD : omission(actor);
            if (expected ? (!same_placement(&live, expected) || expected->state == SA_ACTOR_ITEM_TAKEN) :
                ((world->coverage & SA_WORLD_IDENTITIES) || !(world->coverage & older_omission))) {
                report_actor(play, &live, "unexpected placement");
                return false;
            }
        }
    }
    return true;
}

static Actor* find_actor(PlayState* play, const SaActorRecord* expected) {
    Actor* result = NULL;
    if (expected->origin == SA_ACTOR_SETUP) {
        for (unsigned i = 0; i < ARRAY_COUNT(placements); ++i) {
            const Placement* placement = &placements[i];
            if (placement->instance && placement->instance->update && placement->room == play->roomCtx.curRoom.num &&
                same_placement(expected, &placement->key)) {
                if (result) return NULL;
                result = placement->instance;
            }
        }
        return result;
    }
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_DOOR].first; actor; actor = actor->next) {
        SaActorRecord live;
        if (actor->id == expected->id && actor->update && actor_key(play, actor, &live) && same_placement(expected, &live)) {
            if (result) return NULL;
            result = actor;
        }
    }
    return result;
}

int sa_world_floor_capture(PlayState* play, SaCheckpoint* snapshot) {
    snapshot->dynamic_floor = false;
    const s32 bg = GET_PLAYER(play)->actor.floorBgId;
    if (bg == BGCHECK_SCENE) return true;
    DynaPolyActor* actor = bg >= 0 && bg < BG_ACTOR_MAX ? DynaPoly_GetActor(&play->colCtx, bg) : NULL;
    SaActorRecord target;
    if (!actor || !solid(play, actor) || !actor_key(play, &actor->actor, &target)) return false;
    for (unsigned i = 0; i < snapshot->world.count; ++i) {
        const SaActorRecord* record = &snapshot->world.records[i];
        if (record->state != SA_ACTOR_REBUILT && same_placement(&target, record) &&
            (record->id == ACTOR_OBJ_OSHIHIKI || record->id == ACTOR_OBJ_SWITCH)) {
            snapshot->dynamic_floor = true;
            snapshot->floor_origin = record->origin;
            snapshot->floor_ordinal = record->ordinal;
            return true;
        }
    }
    return false;
}

const DynaPolyActor* sa_world_floor(PlayState* play, const SaCheckpoint* snapshot) {
    if (!snapshot->dynamic_floor) return NULL;
    for (unsigned i = 0; i < snapshot->world.count; ++i) {
        const SaActorRecord* record = &snapshot->world.records[i];
        if (record->origin == snapshot->floor_origin && record->ordinal == snapshot->floor_ordinal &&
            (record->id == ACTOR_OBJ_OSHIHIKI || record->id == ACTOR_OBJ_SWITCH)) {
            DynaPolyActor* actor = (DynaPolyActor*)find_actor(play, record);
            return actor && solid(play, actor) ? actor : NULL;
        }
    }
    return NULL;
}

static int prepare_actor(PlayState* play, Actor* actor) {
    const u32 segment = gSegments[6];
    if (actor->init) {
        if (!Object_IsLoaded(&play->objectCtx, actor->objectSlot)) {
            return 0;
        }
        Actor_SetObjectDependency(play, actor);
        actor->init(actor, play);
        actor->init = NULL;
    }
    int ready = actor->update ? 1 : -1;
    if (ready > 0) {
        if (actor->id == ACTOR_EN_DOOR) {
            EnDoor* door = (EnDoor*)actor;
            if (door->actionFunc == func_80866A5C) {
                func_80866A5C(door, play);
                ready = door->actionFunc == func_80866A5C ? 0 : 1;
            }
        } else if (actor->id == ACTOR_DOOR_SHUTTER) {
            DoorShutter* door = (DoorShutter*)actor;
            if (door->actionFunc == DoorShutter_SetupType && Object_IsLoaded(&play->objectCtx, door->objectSlot)) {
                Actor* player = &GET_PLAYER(play)->actor;
                actor->yawTowardsPlayer = Actor_WorldYawTowardActor(actor, player);
                DoorShutter_SetupType(door, play);
            }
            ready = door->actionFunc == DoorShutter_SetupType ? 0 : 1;
        }
    }
    gSegments[6] = segment;
    return ready;
}

static int restore_block(PlayState* play, ObjOshihiki* block, const SaActorRecord* record) {
    Actor* actor = &block->dyna.actor;
    if (!solid(play, &block->dyna) || !GET_PLAYER(play) || actor->parent || actor->child) {
        return false;
    }
    actor->world.pos = record->position;
    actor->prevPos = record->position;
    actor->home.pos.x = record->position.x;
    actor->home.pos.z = record->position.z;
    block->yawSin = Math_SinS(block->dyna.yRotation);
    block->yawCos = Math_CosS(block->dyna.yRotation);
    ObjOshihiki_SetGround(block, play);
    if (block->floorBgIds[block->highestFloor] != BGCHECK_SCENE || !block->floorPolys[block->highestFloor] ||
        fabsf(actor->floorHeight - record->position.y) > 0.125f) {
        return false;
    }
    const float radius = 299.0f * actor->scale.x;
    const Vec3f bottom = record->position;
    for (unsigned side = 0; side < 2; ++side) {
        Vec3f a = { bottom.x, bottom.y + radius, bottom.z };
        Vec3f b = a;
        if (side == 0) {
            a.x -= radius;
            b.x += radius;
        } else {
            a.z -= radius;
            b.z += radius;
        }
        Vec3f hit;
        CollisionPoly* poly;
        s32 bg;
        if (BgCheck_EntityLineTest2(&play->colCtx, &a, &b, &hit, &poly, true, false, false, false, &bg, actor)) {
            return false;
        }
    }
    block->timer = record->detail;
    block->stateFlags = 0;
    block->dyna.pushForce = 0.0f;
    ObjOshihiki_SetupOnScene(block, play);
    return true;
}

static int restore_lift(PlayState* play, BgF40Flift* lift, const SaActorRecord* record) {
    Actor* actor = &lift->dyna.actor;
    if (!solid(play, &lift->dyna) || actor->home.pos.x != record->position.x ||
        actor->home.pos.z != record->position.z || actor->child || actor->parent) {
        return false;
    }
    const unsigned timer = record->detail & SA_LIFT_TIMER_MASK;
    const int direction = record->detail & SA_LIFT_DOWN ? -1 : 1;
    const float relative = record->position.y - actor->home.pos.y;
    if (record->state == SA_ACTOR_LIFT_TRAVEL && timer < 96) {
        const float expected = (1.0f + direction * Math_CosF(timer * (M_PI / 96.0f))) * 463.4f;
        if (fabsf(relative - expected) > 0.125f) return false;
    } else {
        const float landing = direction == 1 ? 0.0f : 926.8f;
        const float expected = landing + Math_SinF(timer * (M_PI / 24.0f)) * 5.0f;
        if (fabsf(relative - expected) > (timer == 96 ? 5.125f : 0.125f)) return false;
    }
    actor->world.pos = record->position;
    actor->prevPos = record->position;
    actor->params = direction;
    lift->timer = timer;
    lift->actionFunc = record->state == SA_ACTOR_LIFT_WAIT ? func_808D75F0 : func_808D7714;
    return true;
}

int sa_world_reconcile(PlayState* play, const SaWorld* world) {
    if (!world->present) {
        return 1;
    }
    Object_UpdateEntries(&play->objectCtx);
    const s32 room = play->roomCtx.curRoom.num;
    if ((world->coverage & SA_WORLD_ROOM_CLEARED) && room >= 0 && room < 32 &&
        !Flags_GetClear(play, room) && Flags_GetClearTemp(play, room)) {
        cleared_spawn = play;
    }
    Actor_SpawnSetupActors(play, &play->actorCtx);
    if (spawning.clear_bit) {
        play->actorCtx.sceneFlags.clearedRoom &= ~spawning.clear_bit;
        spawning.clear_bit = 0;
        cleared_spawn = NULL;
        return -1;
    }
    cleared_spawn = NULL;
    if (placement_overflow || !verify_live_actors(play, world) ||
        ((world->coverage & SA_WORLD_ROOM_CLEARED) && live_room_enemies(play))) {
        return -1;
    }
    for (unsigned i = 0; i < world->count; ++i) {
        const SaActorRecord* record = &world->records[i];
        if (record->state == SA_ACTOR_ITEM_TAKEN || record->state == SA_ACTOR_REBUILT) continue;
        Actor* actor = find_actor(play, record);
        const int ready = actor ? prepare_actor(play, actor) : -1;
        if (ready <= 0) {
            if (ready < 0) {
                report_actor(play, record, actor ? "initialization removed actor" : "missing placement");
            }
            return ready;
        }
    }
    DynaPoly_UpdateContext(play, &play->colCtx.dyna);
    for (unsigned i = 0; i < world->count; ++i) {
        const SaActorRecord* record = &world->records[i];
        if (record->state == SA_ACTOR_ITEM_TAKEN || record->state == SA_ACTOR_REBUILT) continue;
        Actor* actor = find_actor(play, record);
        if (!actor) {
            return -1;
        }
        if (actor->id == ACTOR_EN_BOX) {
            EnBox* chest = (EnBox*)actor;
            if (record->detail == SA_CHEST_PLAYER_PARENT) {
                Player* player = GET_PLAYER(play);
                if (!player || actor->parent || chest->actionFunc != EnBox_Open) return -1;
                actor->parent = &player->actor;
            }
            EnBox_ClipToGround(chest, play);
            // WaitOpen normally makes the initialized closed chest visible on its first update.
            if (chest->actionFunc == EnBox_WaitOpen) {
                chest->alpha = 255;
            }
        } else if (actor->id == ACTOR_OBJ_OSHIHIKI && !restore_block(play, (ObjOshihiki*)actor, record)) {
            report_actor(play, record, "invalid resting block geometry");
            return -1;
        } else if (actor->id == ACTOR_OBJ_SWITCH && record->detail) {
            ObjSwitch* actor_switch = (ObjSwitch*)actor;
            const unsigned type = OBJ_SWITCH_GET_TYPE(actor);
            if (type == OBJSWITCH_TYPE_CRYSTAL || type == OBJSWITCH_TYPE_CRYSTAL_TARGETABLE) {
                actor_switch->disableCrystalSwitchTimer = record->detail;
                actor_switch->colliderJntSph.base.colType = COLTYPE_NONE;
            } else {
                actor_switch->floorSwitchReleaseTimer = record->detail;
            }
        } else if (actor->id == ACTOR_BG_F40_FLIFT && !restore_lift(play, (BgF40Flift*)actor, record)) {
            report_actor(play, record, "invalid lift path phase");
            return -1;
        }
    }
    DynaPoly_UpdateContext(play, &play->colCtx.dyna);
    return 1;
}

static void advance_lift(SaActorRecord* expected) {
    const unsigned timer = expected->detail & SA_LIFT_TIMER_MASK;
    const unsigned down = expected->detail & SA_LIFT_DOWN;
    if (expected->state == SA_ACTOR_LIFT_TRAVEL) {
        if (timer) {
            const float direction = down ? -1.0f : 1.0f;
            expected->detail = down | (timer - 1);
            expected->position.y = expected->placement.y +
                (1.0f + direction * Math_CosF((timer - 1) * (M_PI / 96.0f))) * 463.4f;
        } else {
            expected->state = SA_ACTOR_LIFT_WAIT;
            expected->detail ^= SA_LIFT_DOWN;
        }
    } else if (down) {
        // The player stands on static or supported resting geometry during this step.
        expected->state = SA_ACTOR_LIFT_TRAVEL;
        expected->detail = SA_LIFT_DOWN | 96;
    } else {
        expected->detail = (timer ? timer : 48) - 1;
        expected->position.y = expected->placement.y + Math_SinF(expected->detail * (M_PI / 24.0f)) * 5.0f;
    }
}

static bool released_switch(PlayState* play, const ObjSwitch* actor, const SaActorRecord* record) {
    const Actor* base = &actor->dyna.actor;
    const bool large = OBJ_SWITCH_GET_TYPE(base) == OBJSWITCH_TYPE_FLOOR_LARGE;
    const unsigned subtype = OBJ_SWITCH_GET_SUBTYPE(base);
    if (actor->floorSwitchReleaseTimer || actor->floorSwitchPlayerSnapState || actor->isPlayingCutscene ||
        !solid(play, &actor->dyna) || Flags_GetSwitch(play, OBJ_SWITCH_GET_SWITCH_FLAG(base)) ||
        fabsf(base->world.pos.x - record->position.x) > 0.125f || fabsf(base->world.pos.y - record->position.y) > 0.125f ||
        fabsf(base->world.pos.z - record->position.z) > 0.125f) {
        return false;
    }
    if (subtype == OBJSWITCH_SUBTYPE_RESET) {
        return actor->actionFunc == (large ? ObjSwitch_LargeFloorSwitchRiseUp : ObjSwitch_FloorSwitchRiseUp);
    }
    return subtype == OBJSWITCH_SUBTYPE_RESET_INVERTED && actor->actionFunc == ObjSwitch_TryPlayCutscene &&
           actor->nextSwitchFlagState &&
           actor->setupFunc == (large ? ObjSwitch_LargeFloorSwitchRiseUpInit : ObjSwitch_FloorSwitchRiseUpInit);
}

static bool registered_collider(Collider* wanted, Collider** entries, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (entries[i] == wanted) return true;
    }
    return false;
}

int sa_world_flags_verify(PlayState* play, const SaWorld* world, const ActorContextSceneFlags* flags) {
    const ActorContextSceneFlags* live = &play->actorCtx.sceneFlags;
    u32 released[4] = {0, 0, 0, 0};
    for (unsigned i = 0; i < world->count; ++i) {
        const SaActorRecord* record = &world->records[i];
        if (record->id != ACTOR_OBJ_SWITCH || record->state != SA_ACTOR_SWITCH_DOWN || record->detail != 1) continue;
        const unsigned type = OBJ_SWITCH_GET_TYPE(record);
        if (type != OBJSWITCH_TYPE_FLOOR && type != OBJSWITCH_TYPE_FLOOR_LARGE) continue;
        const Actor* actor = find_actor(play, record);
        if (actor && released_switch(play, (const ObjSwitch*)actor, record)) {
            const unsigned flag = OBJ_SWITCH_GET_SWITCH_FLAG(record);
            released[flag / 32] |= 1u << (flag % 32);
        }
    }
    for (unsigned i = 0; i < ARRAY_COUNT(released); ++i) {
        if (live->switches[i] != (flags->switches[i] & ~released[i])) return false;
    }
    return live->chest == flags->chest && live->clearedRoom == flags->clearedRoom &&
           live->clearedRoomTemp == flags->clearedRoomTemp &&
           !bcmp((void*)live->collectible, (void*)flags->collectible, sizeof(live->collectible));
}

int sa_world_verify(PlayState* play, const SaWorld* world, bool simulated) {
    if (!world->present) return true;
    if (placement_overflow || !verify_live_actors(play, world) ||
        ((world->coverage & SA_WORLD_ROOM_CLEARED) && live_room_enemies(play))) {
        return false;
    }
    for (unsigned i = 0; i < world->count; ++i) {
        SaActorRecord expected = world->records[i];
        if (!original_placement(play, &expected)) return false;
        if (expected.state == SA_ACTOR_REBUILT) continue;
        if (simulated && expected.id == ACTOR_BG_F40_FLIFT) advance_lift(&expected);
        const SaActorRecord* record = &expected;
        if (record->state == SA_ACTOR_ITEM_TAKEN) {
            if (!Flags_GetCollectible(play, record->params >> 8)) return false;
            continue;
        }
        Actor* actor = find_actor(play, record);
        const bool projectile = record->id == ACTOR_OBJ_SWITCH && projectile_switch(OBJ_SWITCH_GET_TYPE(record));
        if (simulated && projectile && actor) {
            ObjSwitch* actor_switch = (ObjSwitch*)actor;
            const bool eye = OBJ_SWITCH_GET_TYPE(actor) == OBJSWITCH_TYPE_EYE;
            Collider* collider = eye ? &actor_switch->colliderTris.base : &actor_switch->colliderJntSph.base;
            CollisionCheckContext* colliders = &play->colChkCtx;
            if (!registered_collider(collider, colliders->colAC, colliders->colACCount) ||
                (!eye && !registered_collider(collider, colliders->colOC, colliders->colOCCount))) {
                report_actor(play, record, "projectile collider did not register");
                return false;
            }
        } else if (simulated && actor && record->id == ACTOR_OBJ_SWITCH && record->state == SA_ACTOR_SWITCH_DOWN &&
                   record->detail == 1 && released_switch(play, (ObjSwitch*)actor, record)) {
            continue;
        }
        SaActorRecord observed = *record;
        observed.state = 0;
        observed.detail = 0;
        const unsigned detail = simulated && (record->state == SA_ACTOR_BLOCK_RESTING || projectile) && record->detail ?
                                record->detail - 1 : record->detail;
        const bool observed_live = actor && actor_state(play, actor, &observed);
        const bool switch_tick = simulated && !projectile && record->state == SA_ACTOR_SWITCH_DOWN && record->detail &&
                                 (observed.detail == 6 || observed.detail + 1 == record->detail);
        if (!observed_live || observed.state != record->state || (observed.detail != detail && !switch_tick) ||
            fabsf(observed.position.x - record->position.x) > 0.125f ||
            fabsf(observed.position.y - record->position.y) > 0.125f ||
            fabsf(observed.position.z - record->position.z) > 0.125f) {
            report_actor(play, record, simulated ? "first update behavior changed" : "restored behavior differs");
            report_actor(play, &observed, "observed actor state");
            return false;
        }
    }
    return true;
}
