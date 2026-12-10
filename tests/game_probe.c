// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

/* This separate NRM only prepares isolated gameplay scenarios. packages never include it. */
#include "global.h"
#include "modding.h"
#include "recompconfig.h"
#include "recomputils.h"
#include "sa_participant.h"
#include "sys_flashrom.h"
#include "overlays/actors/ovl_En_Box/z_en_box.h"

/* gameplay_keep.xml declares DOOR_LIMB_NONE followed by four limbs. */
enum { DOOR_LIMB_MAX = 5 };
#include "overlays/actors/ovl_En_Door/z_en_door.h"
#include "overlays/actors/ovl_Bg_F40_Flift/z_bg_f40_flift.h"
#include "overlays/actors/ovl_Obj_Oshihiki/z_obj_oshihiki.h"
#include "overlays/actors/ovl_Door_Shutter/z_door_shutter.h"
#include "overlays/actors/ovl_Obj_Warpstone/z_obj_warpstone.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/kaleido_scope/ovl_kaleido_scope/z_kaleido_scope.h"

RECOMP_IMPORT("polsala_save_anywhere", int sa_register_participant_phased(unsigned api, const SaParticipant* participant,
                                                                       SaParticipantVerify verify));
RECOMP_IMPORT("*", void recomp_do_autosave(PlayState* play));
void Interface_StartBottleTimer(s16 seconds, s16 timer_id);
void Interface_StartTimer(s16 timer_id, s16 seconds);
s32 SysFlashrom_ReadData(void* data, u32 page, u32 count);
void func_808A1090(DoorShutter* shutter, PlayState* play);
s32 func_808A0E28(DoorShutter* shutter, PlayState* play);
void ObjOshihiki_OnScene(ObjOshihiki* block, PlayState* play);
void EnBox_Open(EnBox* chest, PlayState* play);
void func_80866B20(EnDoor* door, PlayState* play);
void func_80839E74(Player* player, PlayState* play);
Actor* Actor_SpawnEntry(ActorContext* context, ActorEntry* entry, PlayState* play);
static u8 probe_sequence;
static s32 watched_chest = -1;
static Actor* chest_subject;
static s16 chest_scene;
static Vec3f chest_approach;
static bool chest_opened;
static Vec3f pickup_return;
static bool pickup_taken;
static bool pickup_prepared;
static s32 pickup_initial_value;
enum { PICKUP_RUPEE = 1, PICKUP_KEY, PICKUP_RUPEE_FLAG = 2, PICKUP_KEY_FLAG = 24 };
static s32 watched_switch = -1;
static bool watched_switch_set;
static bool hot_water_fixture;
static PlayState* hot_water_owner;
static PlayState* countdown_owner;
static bool attempted_flash;
static bool flash_join_needed;
static unsigned failed_participant_attempts;
static unsigned participant_captures;
static bool participant_pending;
static bool participant_reset;
static bool duplicated_placement;
static PlayState* probe_actor_owner;
static s32 last_timer_sample;
static s8 expected_room = -1;
static Actor* shutter_subject;
static bool prepare_interaction;
static bool seek_keyed_shutter;
static bool traversed_shutter;
static s32 watched_lock = -1;
static s32 previous_ocarina_mode;
static s32 owl_choice = -1;
enum { MECHANIC_CRYSTAL = 1, MECHANIC_BLOCK, MECHANIC_COMBAT, MECHANIC_LIFT, MECHANIC_EYE, EYE_FIXTURE_FLAG = 31 };
static PlayState* mechanic_owner;
static Actor* mechanic_block;
static Vec3f block_start;
static unsigned block_camera_frames;
static bool block_finished;
static s32 mechanic_switch = -1;
static bool mechanic_combat;
static BgF40Flift* mechanic_lift;
static ActorEntry fixture_entries[256];
static unsigned combat_shots;
static unsigned combat_deaths;

RECOMP_HOOK("Scene_CommandObjectList")
void sa_probe_load_lift_object(PlayState* play, SceneCmd* command) {
    ObjectContext* objects = &play->objectCtx;
    if (recomp_get_config_u32("mechanic") == MECHANIC_LIFT && play->sceneId == SCENE_INISIE_N &&
        play->roomCtx.curRoom.num == 0 && objects->numEntries == objects->numPersistentEntries &&
        Object_GetSlot(objects, OBJECT_F40_OBJ) < 0 &&
        objects->numEntries + command->objectList.num < ARRAY_COUNT(objects->slots) - 1) {
        const s32 slot = Object_SpawnPersistent(objects, OBJECT_F40_OBJ);
        recomp_printf("[Save Anywhere gameplay probe] loaded stock elevator object slot=%d\n", slot);
    }
}

RECOMP_HOOK("EnFirefly_SetupDie")
void sa_probe_keese_defeated(Actor* actor) {
    if (recomp_get_config_u32("mechanic") == MECHANIC_COMBAT) {
        recomp_printf("[Save Anywhere gameplay probe] stock keese entered death action count=%u\n", ++combat_deaths);
    }
}

RECOMP_HOOK("Actor_SpawnSetupActors")
void sa_probe_add_fixture_actor(PlayState* play, ActorContext* ctx) {
    const unsigned mechanic = recomp_get_config_u32("mechanic");
    const bool lift = mechanic == MECHANIC_LIFT && play->sceneId == SCENE_INISIE_N;
    const bool eye = mechanic == MECHANIC_EYE && play->sceneId == SCENE_INISIE_N;
    const bool block = mechanic == MECHANIC_BLOCK && play->sceneId == SCENE_HAKUGIN;
    const bool key = recomp_get_config_u32("fixed_pickup") == PICKUP_KEY && play->sceneId == SCENE_MITURIN;
    if ((!lift && !block && !key && !eye) || play->roomCtx.curRoom.num != (key ? 2 : 0) || !play->setupActorList ||
        play->setupActorList == fixture_entries || play->numSetupActors <= 0 ||
        play->numSetupActors >= ARRAY_COUNT(fixture_entries)) {
        return;
    }
    /* Put the stock mechanism on accessible ground, using the same placement
     * in all visits. Interaction, state changes and collision use stock code. */
    Lib_MemCpy(fixture_entries, play->setupActorList, play->numSetupActors * sizeof(ActorEntry));
    ActorEntry entry = {.id = ACTOR_EN_ITEM00, .pos = {0, -1185, 2190},
                        .params = (PICKUP_KEY_FLAG << 8) | ITEM00_SMALL_KEY};
    if (lift) entry = (ActorEntry){.id = ACTOR_BG_F40_FLIFT, .pos = {0, 125, 490}};
    if (block) entry = (ActorEntry){.id = ACTOR_OBJ_OSHIHIKI, .pos = {0, 0, 1840}, .params = (s16)0x8000};
    if (eye) entry = (ActorEntry){.id = ACTOR_OBJ_SWITCH, .pos = {0, 130, 695},
                                  .params = (EYE_FIXTURE_FLAG << 8) | OBJSWITCH_TYPE_EYE};
    fixture_entries[play->numSetupActors++] = entry;
    play->setupActorList = fixture_entries;
    recomp_printf("[Save Anywhere gameplay probe] inserted mechanic=%u placement\n", mechanic);
}

RECOMP_HOOK("Sram_StartWriteToFlashOwlSave")
void sa_probe_owl_write(SramContext* sram) {
    if (recomp_get_config_u32("owl_save")) {
        recomp_printf("[Save Anywhere gameplay probe] stock owl save requested\n");
    }
}

RECOMP_HOOK("Message_DisplayOcarinaStaff")
void sa_probe_ocarina_ready(PlayState* play, u16 action) {
    if (recomp_get_config_u32("time_song") && action == OCARINA_ACTION_FREE_PLAY) {
        recomp_printf("[Save Anywhere gameplay probe] ocarina staff ready\n");
    }
}

static void position_player(Player* player, Vec3f point, s16 yaw, CollisionPoly* floor, s32 bg) {
    player->actor.world.pos = point;
    player->actor.prevPos = point;
    player->actor.home.pos = point;
    player->actor.shape.rot.y = player->actor.world.rot.y = player->currentYaw = yaw;
    player->actor.velocity.y = 0.0f;
    player->actor.speed = player->linearVelocity = 0.0f;
    player->actor.floorPoly = floor;
    player->actor.floorBgId = bg;
    player->actor.floorHeight = point.y;
    player->actor.bgCheckFlags |= BGCHECKFLAG_GROUND;
    player->fallStartHeight = point.y;
}

static bool face_mechanic(PlayState* play, Player* player, Actor* actor, float distance, s16* direction) {
    const float height = actor->id == ACTOR_EN_FIREFLY ? 220.0f :
                         actor->id == ACTOR_OBJ_SWITCH && OBJ_SWITCH_GET_TYPE(actor) == OBJSWITCH_TYPE_EYE ? 65.0f : 15.0f;
    for (unsigned side = 0; side < 4; ++side) {
        const s16 radial = actor->shape.rot.y + side * 0x4000;
        Vec3f point = {actor->world.pos.x + distance * Math_SinS(radial), actor->world.pos.y + 35.0f,
                      actor->world.pos.z + distance * Math_CosS(radial)};
        CollisionPoly* floor;
        s32 bg;
        const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &floor, &bg, &player->actor, &point);
        if (!floor || bg != BGCHECK_SCENE || fabsf(y - actor->world.pos.y) > height) continue;
        point.y = y;
        CollisionPoly* wall;
        s32 wall_bg;
        Vec3f checked;
        if (BgCheck_EntitySphVsWall4(&play->colCtx, &checked, &point, &point, player->ageProperties->wallCheckRadius,
                                     &wall, &wall_bg, &player->actor, 26.8f)) continue;
        *direction = radial + 0x8000;
        position_player(player, point, *direction, floor, bg);
        return true;
    }
    return false;
}

static bool probe_floor(PlayState* play, Player* player, Vec3f point, s32 required_bg, s16 yaw) {
    CollisionPoly* floor;
    s32 bg;
    const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &floor, &bg, &player->actor, &point);
    if (!floor || bg != required_bg || y < BGCHECK_Y_MIN) return false;
    point.y = y;
    position_player(player, point, yaw, floor, bg);
    return true;
}

static bool clear_fixture_ground(PlayState* play, Player* player, Vec3f point, s16 yaw) {
    CollisionPoly* floor = NULL;
    s32 bg;
    point.y = BgCheck_EntityRaycastFloor5(&play->colCtx, &floor, &bg, &player->actor, &point);
    if (!floor || bg != BGCHECK_SCENE || point.y < BGCHECK_Y_MIN) return false;
    Vec3f result;
    f32 ceiling;
    CollisionPoly* obstruction;
    if (BgCheck_EntitySphVsWall4(&play->colCtx, &result, &point, &point, player->ageProperties->wallCheckRadius,
                                 &obstruction, &bg, &player->actor, 26.8f) ||
        BgCheck_EntityCheckCeiling(&play->colCtx, &ceiling, &point, player->ageProperties->ceilingCheckHeight,
                                  &obstruction, &bg, &player->actor)) return false;
    position_player(player, point, yaw, floor, BGCHECK_SCENE);
    return true;
}

static s32 pickup_value(bool key) {
    const int map = gSaveContext.mapIndex;
    if (!key) return gSaveContext.save.saveInfo.playerData.rupees;
    return map >= 0 && (unsigned)map < ARRAY_COUNT(gSaveContext.save.saveInfo.inventory.dungeonKeys) ?
           DUNGEON_KEY_COUNT(map) : -1;
}

static void prepare_fixed_pickup(PlayState* play, Player* player, bool key) {
    if (pickup_taken) {
        Vec3f point = pickup_return;
        point.y += 15.0f;
        if (clear_fixture_ground(play, player, point, player->currentYaw)) {
            recomp_printf("[Save Anywhere gameplay probe] returned to open ground after fixed pickup\n");
        }
        return;
    }
    const s16 flag = key ? PICKUP_KEY_FLAG : PICKUP_RUPEE_FLAG;
    const s16 item = key ? ITEM00_SMALL_KEY : ITEM00_RUPEE_RED;
    for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_MISC].first; actor; actor = actor->next) {
        if (actor->id != ACTOR_EN_ITEM00 || !actor->update || actor->init ||
            ((EnItem00*)actor)->collectibleFlag != flag || actor->params != item) continue;
        const Vec3f previous = player->actor.world.pos;
        Vec3f point = actor->world.pos;
        point.y += 15.0f;
        if (!clear_fixture_ground(play, player, point, player->currentYaw)) continue;
        if (!pickup_prepared) {
            pickup_return = previous;
            pickup_initial_value = pickup_value(key);
        }
        pickup_prepared = true;
        recomp_printf("[Save Anywhere gameplay probe] positioned at fixed pickup flag=%d value=%d\n", flag,
                      pickup_initial_value);
        return;
    }
}

static void prepare_mechanic(PlayState* play, Player* player, unsigned mechanic) {
    if (mechanic_owner != play) {
        mechanic_owner = play;
        mechanic_block = NULL;
        block_finished = false;
        mechanic_switch = -1;
        mechanic_combat = false;
        mechanic_lift = NULL;
    }
    const unsigned category = mechanic == MECHANIC_COMBAT ? ACTORCAT_ENEMY :
                              mechanic == MECHANIC_BLOCK ? ACTORCAT_PROP :
                              mechanic == MECHANIC_LIFT ? ACTORCAT_BG : ACTORCAT_SWITCH;
    if (mechanic == MECHANIC_BLOCK && block_finished) {
        static const Vec3f floor_points[] = {
            {0, 35, 2015}, {32, 35, 2000}, {-32, 35, 2000}, {0, 35, 1990},
            {32, 35, 1930}, {-32, 35, 1930}, {0, 35, 1850},
        };
        for (unsigned i = 0; i < ARRAY_COUNT(floor_points); ++i) {
            if (!clear_fixture_ground(play, player, floor_points[i], 0x8000)) continue;
            func_80839E74(player, play);
            recomp_printf("[Save Anywhere gameplay probe] positioned on safe ground after block push\n");
            return;
        }
        recomp_printf("[Save Anywhere gameplay probe] blocked Snowhead fixture corridor\n");
        return;
    }
    for (Actor* actor = play->actorCtx.actorLists[category].first; actor; actor = actor->next) {
        if (!actor->update || actor->init || actor->room != play->roomCtx.curRoom.num) continue;
        float distance = mechanic == MECHANIC_COMBAT ? 65.0f : 38.0f;
        if (mechanic == MECHANIC_LIFT) {
            if (actor->id != ACTOR_BG_F40_FLIFT) continue;
            BgF40Flift* lift = (BgF40Flift*)actor;
            if (lift->dyna.bgId < 0 || lift->dyna.bgId >= BG_ACTOR_MAX) continue;
            Vec3f point = actor->world.pos;
            point.y = play->colCtx.dyna.bgActors[lift->dyna.bgId].maxY + 10.0f;
            if (probe_floor(play, player, point, lift->dyna.bgId, player->currentYaw)) {
                /* Let the stock player land even if the lift bobs away this frame. */
                player->actor.world.pos.y += 3.0f;
                player->actor.prevPos.y += 3.0f;
                player->actor.bgCheckFlags &= ~BGCHECKFLAG_GROUND;
                mechanic_lift = lift;
                recomp_printf("[Save Anywhere gameplay probe] positioned for mechanic lift\n");
                return;
            }
            recomp_printf("[Save Anywhere gameplay probe] could not find elevator top collision bg=%d y=%d\n",
                          lift->dyna.bgId, (s32)actor->world.pos.y);
            continue;
        }
        if (mechanic == MECHANIC_CRYSTAL) {
            if (actor->id != ACTOR_OBJ_SWITCH || OBJ_SWITCH_GET_TYPE(actor) != OBJSWITCH_TYPE_CRYSTAL ||
                Flags_GetSwitch(play, OBJ_SWITCH_GET_SWITCH_FLAG(actor))) continue;
        } else if (mechanic == MECHANIC_EYE) {
            if (actor->id != ACTOR_OBJ_SWITCH || OBJ_SWITCH_GET_TYPE(actor) != OBJSWITCH_TYPE_EYE ||
                OBJ_SWITCH_GET_SWITCH_FLAG(actor) != EYE_FIXTURE_FLAG || Flags_GetSwitch(play, EYE_FIXTURE_FLAG)) continue;
            distance = 65.0f;
        } else if (mechanic == MECHANIC_BLOCK) {
            if (actor->id != ACTOR_OBJ_OSHIHIKI || (u16)actor->params != 0x8000 || ((ObjOshihiki*)actor)->cantMove) continue;
            distance = actor->scale.x * 300.0f + player->ageProperties->wallCheckRadius + 6.0f;
        } else if (actor->id != ACTOR_EN_FIREFLY || !actor->colChkInfo.health) {
            continue;
        }
        s16 yaw;
        bool positioned = face_mechanic(play, player, actor, distance, &yaw);
        if (!positioned && mechanic == MECHANIC_COMBAT) {
            positioned = face_mechanic(play, player, actor, 40.0f, &yaw) ||
                         face_mechanic(play, player, actor, 95.0f, &yaw);
        }
        if (!positioned) continue;
        if (mechanic == MECHANIC_CRYSTAL || mechanic == MECHANIC_EYE) {
            mechanic_switch = OBJ_SWITCH_GET_SWITCH_FLAG(actor);
            recomp_printf("[Save Anywhere gameplay probe] positioned for mechanic %s flag=%d\n",
                          mechanic == MECHANIC_EYE ? "eye" : "crystal", mechanic_switch);
        } else if (mechanic == MECHANIC_BLOCK) {
            mechanic_block = actor;
            block_start = actor->world.pos;
            block_camera_frames = 16;
            recomp_printf("[Save Anywhere gameplay probe] positioned for mechanic block\n");
        } else {
            mechanic_combat = true;
            recomp_printf("[Save Anywhere gameplay probe] positioned for mechanic combat enemy=%04x arrows=%d\n",
                          actor->id, AMMO(ITEM_BOW));
        }
        return;
    }
}

static void observe_mechanic(PlayState* play) {
    if (mechanic_owner != play) return;
    if (mechanic_switch >= 0 && Flags_GetSwitch(play, mechanic_switch)) {
        const char* type = recomp_get_config_u32("mechanic") == MECHANIC_EYE ? "eye" : "crystal";
        recomp_printf("[Save Anywhere gameplay probe] %s activated after player input flag=%d\n", type, mechanic_switch);
        mechanic_switch = -1;
    }
    if (mechanic_block) {
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_PROP].first; actor; actor = actor->next) {
            if (actor == mechanic_block && block_camera_frames && !--block_camera_frames) {
                const s16 camera = Camera_GetInputDirYaw(GET_ACTIVE_CAM(play));
                const s16 yaw = Actor_WorldYawTowardActor(&GET_PLAYER(play)->actor, actor);
                const unsigned relative = (u16)(yaw - camera + 0x2000) >> 14;
                recomp_printf("[Save Anywhere gameplay probe] positioned for mechanic block direction=%c\n", "wdsa"[relative]);
            }
            if (actor == mechanic_block && actor->update && ((ObjOshihiki*)actor)->actionFunc == ObjOshihiki_OnScene &&
                (fabsf(actor->world.pos.x - block_start.x) > 10.0f || fabsf(actor->world.pos.z - block_start.z) > 10.0f)) {
                recomp_printf("[Save Anywhere gameplay probe] block moved after player input\n");
                mechanic_block = NULL;
                block_finished = true;
                break;
            }
        }
    }
    const s32 room = play->roomCtx.curRoom.num;
    if (mechanic_combat && room >= 0 && Flags_GetClearTemp(play, room)) {
        recomp_printf("[Save Anywhere gameplay probe] room cleared after player combat room=%d permanent=%d\n",
                      room, Flags_GetClear(play, room) != 0);
        mechanic_combat = false;
    }
    if (mechanic_lift && mechanic_lift->dyna.actor.update && mechanic_lift->timer >= 55 &&
        mechanic_lift->dyna.actor.world.pos.y > mechanic_lift->dyna.actor.home.pos.y + 20.0f &&
        probe_floor(play, GET_PLAYER(play), (Vec3f){0, 125, 746}, BGCHECK_SCENE, 0)) {
        recomp_printf("[Save Anywhere gameplay probe] lift travelled after player contact timer=%d\n", mechanic_lift->timer);
        mechanic_lift = NULL;
    }
}

static bool near_chest(PlayState* play, Player* player, Actor* actor) {
    static const float sides[] = {0.0f, -12.0f, 12.0f};
    static const float distances[] = {32.0f, 38.0f, 44.0f};
    const s16 yaw = actor->shape.rot.y;
    const float sn = Math_SinS(yaw);
    const float cs = Math_CosS(yaw);
    for (unsigned i = 0; i < ARRAY_COUNT(distances); ++i) {
        for (unsigned j = 0; j < ARRAY_COUNT(sides); ++j) {
            Vec3f point = {actor->world.pos.x - distances[i] * sn + sides[j] * cs, actor->world.pos.y + 8.0f,
                           actor->world.pos.z - distances[i] * cs - sides[j] * sn};
            CollisionPoly* poly;
            s32 bg;
            const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &poly, &bg, &player->actor, &point);
            if (!poly || bg != BGCHECK_SCENE || fabsf(y - actor->world.pos.y) > 8.0f) continue;
            point.y = y;
            Vec3f checked;
            CollisionPoly* wall;
            s32 wall_bg;
            if (BgCheck_EntitySphVsWall4(&play->colCtx, &checked, &point, &point, player->ageProperties->wallCheckRadius,
                                         &wall, &wall_bg, &player->actor, 26.8f)) continue;
            position_player(player, point, Actor_WorldYawTowardPoint(actor, &point) + 0x8000, poly, bg);
            return true;
        }
    }
    return false;
}

static bool near_owl(PlayState* play, Player* player, Actor* actor) {
    const f32 talk_range = actor->colChkInfo.cylRadius + 50.0f;
    for (unsigned side = 0; side < 8; ++side) {
        const s16 radial = actor->shape.rot.y + side * 0x2000;
        const f32 reach = talk_range - 3.0f;
        Vec3f point = {actor->world.pos.x + reach * Math_SinS(radial), actor->world.pos.y + talk_range,
                      actor->world.pos.z + reach * Math_CosS(radial)};
        CollisionPoly* floor;
        s32 bg;
        const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &floor, &bg, &player->actor, &point);
        if (!floor || bg != BGCHECK_SCENE || fabsf(y - actor->world.pos.y) >= talk_range) continue;
        point.y = y;
        CollisionPoly* wall;
        s32 wall_bg;
        Vec3f unblocked;
        if (BgCheck_EntitySphVsWall4(&play->colCtx, &unblocked, &point, &point, player->ageProperties->wallCheckRadius,
                                     &wall, &wall_bg, &player->actor, 26.8f)) continue;
        position_player(player, point, radial + 0x8000, floor, bg);
        return true;
    }
    return false;
}

static bool near_floor_switch(PlayState* play, Player* player, Actor* actor) {
    const unsigned type = OBJ_SWITCH_GET_TYPE(actor);
    const unsigned subtype = OBJ_SWITCH_GET_SUBTYPE(actor);
    const bool inverted = subtype == OBJSWITCH_SUBTYPE_RESET_INVERTED;
    if (actor->id != ACTOR_OBJ_SWITCH || !actor->update || actor->init || OBJ_SWITCH_IS_FROZEN(actor) ||
        (type != OBJSWITCH_TYPE_FLOOR && (type != OBJSWITCH_TYPE_FLOOR_LARGE || player->transformation != PLAYER_FORM_GORON)) ||
        (Flags_GetSwitch(play, OBJ_SWITCH_GET_SWITCH_FLAG(actor)) != 0) != inverted) {
        return false;
    }
    const DynaPolyActor* floor = (DynaPolyActor*)actor;
    Vec3f point = actor->world.pos;
    point.y += 40.0f;
    CollisionPoly* poly;
    s32 bg;
    const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &poly, &bg, &player->actor, &point);
    if (!poly || bg != floor->bgId) {
        recomp_printf("[Save Anywhere gameplay probe] switch floor mismatch actual=%d expected=%d\n", bg, floor->bgId);
        return false;
    }
    point.y = y + 3.0f;
    position_player(player, point, player->actor.shape.rot.y, poly, bg);
    player->actor.floorHeight = y;
    watched_switch = OBJ_SWITCH_GET_SWITCH_FLAG(actor);
    watched_switch_set = !inverted;
    return true;
}

static bool near_shutter(PlayState* play, Player* player, Actor* actor) {
    const unsigned ordinal = DOOR_GET_TRANSITION_ID(actor);
    if (actor->id != ACTOR_DOOR_SHUTTER || !actor->update || actor->init || ordinal >= play->doorCtx.numTransitionActors) {
        return false;
    }
    DoorShutter* shutter = (DoorShutter*)actor;
    if (shutter->actionFunc != func_808A1090 || shutter->slidingDoor.unk_15C ||
        (seek_keyed_shutter ? shutter->doorType != 4 || shutter->unk_166 != 10 : shutter->unk_166 != 0)) {
        return false;
    }
    if (seek_keyed_shutter && (gSaveContext.mapIndex < 0 ||
        (unsigned)gSaveContext.mapIndex >= ARRAY_COUNT(gSaveContext.save.saveInfo.inventory.dungeonKeys))) {
        return false;
    }
    const TransitionActorEntry* entry = &play->doorCtx.transitionActorList[ordinal];
    const int room = play->roomCtx.curRoom.num;
    const int side = entry->sides[0].room == room ? 0 : entry->sides[1].room == room ? 1 : -1;
    if (side < 0 || entry->sides[1 - side].room < 0 || entry->sides[1 - side].room == room) return false;
    const unsigned excluded_room = recomp_get_config_u32("exclude_shutter_room");
    if (excluded_room && (unsigned)entry->sides[1 - side].room == excluded_room - 1) return false;
    const float distance = side == 0 ? -32.0f : 32.0f;
    const s16 yaw = actor->shape.rot.y;
    Vec3f point = {actor->world.pos.x + distance * Math_SinS(yaw), actor->world.pos.y + 16.0f,
                   actor->world.pos.z + distance * Math_CosS(yaw)};
    CollisionPoly* poly;
    s32 bg;
    const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &poly, &bg, &player->actor, &point);
    if (!poly || bg != BGCHECK_SCENE || fabsf(y - actor->world.pos.y) > 8.0f) return false;
    point.y = y;
    const Vec3f previous = player->actor.world.pos;
    const s16 previous_yaw = player->actor.shape.rot.y;
    CollisionPoly* previous_floor = player->actor.floorPoly;
    const s32 previous_bg = player->actor.floorBgId;
    position_player(player, point, side == 0 ? yaw : (s16)(yaw + 0x8000), poly, bg);
    if (func_808A0E28(shutter, play) != (side == 0 ? -1 : 1)) {
        position_player(player, previous, previous_yaw, previous_floor, previous_bg);
        return false;
    }
    if (seek_keyed_shutter) {
        watched_lock = DOORSHUTTER_GET_SWITCH_FLAG(actor);
        DUNGEON_KEY_COUNT(gSaveContext.mapIndex) = 1;
    }
    expected_room = entry->sides[1 - side].room;
    shutter_subject = actor;
    recomp_printf("[Save Anywhere gameplay probe] positioned near shutter from=%d destination=%d\n", room, expected_room);
    return true;
}

static bool near_knob(PlayState* play, Player* player, Actor* actor) {
    if (actor->id != ACTOR_EN_DOOR || !actor->update || actor->init) return false;
    const unsigned ordinal = DOOR_GET_TRANSITION_ID(actor);
    if (ordinal >= play->doorCtx.numTransitionActors) return false;
    const TransitionActorEntry* entry = &play->doorCtx.transitionActorList[ordinal];
    EnDoor* door = (EnDoor*)actor;
    if (door->actionFunc != func_80866B20 || door->unk_1A6 || door->openTimer || door->knobDoor.playOpenAnim ||
        (door->doorType != ENDOOR_TYPE_1 && (door->doorType != ENDOOR_TYPE_0 || door->switchFlag != 127))) {
        return false;
    }
    const s16 yaw = actor->shape.rot.y;
    for (s32 side = -1; side <= 1; side += 2) {
        if (entry->sides[side > 0].room != play->roomCtx.curRoom.num) continue;
        const f32 distance = side * 32.0f;
        Vec3f point = {actor->world.pos.x + distance * Math_SinS(yaw), actor->world.pos.y + 16.0f,
                       actor->world.pos.z + distance * Math_CosS(yaw)};
        CollisionPoly* floor;
        s32 bg;
        const f32 y = BgCheck_EntityRaycastFloor5(&play->colCtx, &floor, &bg, &player->actor, &point);
        if (!floor || bg != BGCHECK_SCENE || fabsf(y - actor->world.pos.y) > 8.0f) continue;
        if (!clear_fixture_ground(play, player, point, side < 0 ? yaw : (s16)(yaw + 0x8000))) continue;
        recomp_printf("[Save Anywhere gameplay probe] positioned near knob placement=%u\n", ordinal);
        return true;
    }
    return false;
}

RECOMP_HOOK("EnDoor_Update")
void sa_probe_knob_update(Actor* actor, PlayState* play) {
    if (recomp_get_config_u32("knob_door")) {
        const EnDoor* door = (const EnDoor*)actor;
        if (door->actionFunc == func_80866B20 && door->knobDoor.playOpenAnim) {
            recomp_printf("[Save Anywhere gameplay probe] stock knob opened placement=%u\n", DOOR_GET_TRANSITION_ID(actor));
        }
    }
}

RECOMP_HOOK("TitleSetup_Init")
void sa_probe_title(GameState* state) {
    recomp_printf("[Save Anywhere gameplay probe] entered title setup\n");
}

static unsigned probe_capture(PlayState* play, u8* output, unsigned capacity) {
    if (!capacity) return 0;
    const unsigned chest_fixture = recomp_get_config_u32("chest_fixture");
    if (chest_fixture && play->sceneId == SCENE_00KEIKOKU) {
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_CHEST].first; actor; actor = actor->next) {
            if (actor->id != ACTOR_EN_BOX || ENBOX_GET_CHEST_FLAG(actor) != chest_fixture - 1) continue;
            const EnBox* chest = (const EnBox*)actor;
            const s32 bg = chest->dyna.bgId;
            recomp_printf("[Save Anywhere gameplay probe] capture chest open=%d treasure=%d frame=%d/%d init=%d parent=%d alpha=%u dyna=%d flags=%04x\n",
                          chest->actionFunc == EnBox_Open, Flags_GetTreasure(play, ENBOX_GET_CHEST_FLAG(actor)) != 0,
                          (s32)(chest->skelAnime.curFrame * 100), (s32)(chest->skelAnime.endFrame * 100),
                          actor->init != NULL, actor->parent != NULL, chest->alpha, bg,
                          bg >= 0 && bg < BG_ACTOR_MAX ? play->colCtx.dyna.bgActorFlags[bg] : 0);
            break;
        }
    }
    if (++participant_captures == 2 && recomp_get_config_u32("flash_boundary") == 1) {
        const unsigned file = gSaveContext.fileNum * 2;
        const u32 page = gFlashSaveStartPages[file];
        const u32 count = gFlashSaveNumPages[file];
        if (SysFlashrom_ReadData(play->sramCtx.saveBuf, page, count) == 0) {
            SysFlashrom_WriteDataAsync(play->sramCtx.saveBuf, page, count);
            flash_join_needed = true;
            recomp_printf("[Save Anywhere gameplay probe] original flash request submitted before destructive admission\n");
        }
    }
    output[0] = probe_sequence;
    return 1;
}

static int probe_validate(const u8* data, unsigned size) {
    return size == 1;
}

static void probe_async_flash(PlayState* play) {
    const unsigned file = gSaveContext.fileNum * 2;
    Sram_SetFlashPagesDefault(&play->sramCtx, gFlashSaveStartPages[file], gFlashSaveNumPages[file]);
    Sram_StartWriteToFlashDefault(&play->sramCtx);
}

static int probe_restore(PlayState* play, const u8* data, unsigned size) {
    if (!probe_validate(data, size)) return false;
    const unsigned failure = recomp_get_config_u32("fail_restore");
    if (failure == 1 || (failure == 2 && failed_participant_attempts < 2)) {
        ++failed_participant_attempts;
        return false;
    }
    if (!attempted_flash && recomp_get_config_u32("attempt_flash")) {
        attempted_flash = true;
        recomp_do_autosave(play);
        SysFlashrom_WriteDataAsync(play->sramCtx.saveBuf, play->sramCtx.curPage, play->sramCtx.numPages);
        const s32 result = SysFlashrom_AwaitResult();
        recomp_printf("[Save Anywhere gameplay probe] attempted autosave during restore, flash result=%d\n", result);
    }
    probe_sequence = data[0];
    participant_pending = true;
    recomp_printf("[Save Anywhere gameplay probe] restored participant sequence=%u\n", probe_sequence);
    return true;
}

RECOMP_HOOK("Actor_UpdateAll")
void sa_probe_actor_begin(PlayState* play, ActorContext* ctx) {
    probe_actor_owner = play;
}

static void duplicate_stock_placement(PlayState* play) {
    if (duplicated_placement || !recomp_get_config_u32("duplicate_actor") || !play->setupActorList ||
        play->numSetupActors >= 0) return;
    for (unsigned i = 0; i < (unsigned)-play->numSetupActors; ++i) {
        ActorEntry* entry = &play->setupActorList[i];
        if ((entry->id & 0x1fff) != ACTOR_EN_BOX || ENBOX_GET_TYPE(entry) != ENBOX_TYPE_SMALL) continue;
        const s16 loaded = play->numSetupActors;
        play->numSetupActors = -loaded;
        duplicated_placement = Actor_SpawnEntry(&play->actorCtx, entry, play) != NULL;
        play->numSetupActors = loaded;
        if (duplicated_placement) {
            recomp_printf("[Save Anywhere gameplay probe] duplicate stock chest placement=%u\n", i);
        }
        return;
    }
}

RECOMP_HOOK_RETURN("Actor_UpdateAll")
void sa_probe_participant_tick(void) {
    PlayState* play = probe_actor_owner;
    probe_actor_owner = NULL;
    if (flash_join_needed) {
        flash_join_needed = false;
        recomp_printf("[Save Anywhere gameplay probe] admitted request completion=%d\n", SysFlashrom_AwaitResult());
    }
    if (!participant_pending || !play) return;
    participant_pending = false;
    duplicate_stock_placement(play);
    if (!attempted_flash && recomp_get_config_u32("flash_boundary") == 2) {
        attempted_flash = true;
        probe_async_flash(play);
        recomp_printf("[Save Anywhere gameplay probe] async flash request during controlled simulation status=%d\n",
                      play->sramCtx.status);
    }
    const unsigned mode = recomp_get_config_u32("participant_update");
    if (mode == 2 && !participant_reset) {
        participant_reset = true;
        probe_sequence ^= 0x80;
    } else if (mode) {
        ++probe_sequence;
    }
}

static int probe_verify(PlayState* play, const u8* data, unsigned size, SaParticipantPhase phase) {
    const unsigned mode = recomp_get_config_u32("participant_update");
    const bool simulated = phase == SA_PARTICIPANT_AFTER_SIMULATION;
    const u8 expected = data[0] + (simulated && mode != 0);
    if (simulated) {
        recomp_printf("[Save Anywhere gameplay probe] participant first update expected=%u observed=%u\n",
                      expected, probe_sequence);
    }
    return probe_validate(data, size) && probe_sequence == expected;
}

RECOMP_CALLBACK("*", recomp_after_play_init)
void sa_probe_bottle(PlayState* play) {
    mechanic_owner = NULL;
    hot_water_owner = NULL;
    countdown_owner = NULL;
    if (hot_water_fixture) {
        hot_water_fixture = false;
        hot_water_owner = play;
    }
    if (recomp_get_config_u32("countdown") && probe_sequence == 1) countdown_owner = play;
}

RECOMP_CALLBACK("*", recomp_after_play_update)
void sa_probe_start_bottle(PlayState* play) {
    if ((hot_water_owner != play && countdown_owner != play) || play->transitionTrigger != TRANS_TRIGGER_OFF ||
        play->transitionMode != TRANS_MODE_OFF || play->pauseCtx.state != PAUSE_STATE_OFF ||
        play->msgCtx.msgMode != MSGMODE_NONE || Play_InCsMode(play)) {
        return;
    }
    if (hot_water_owner == play) {
        hot_water_owner = NULL;
        gSaveContext.save.saveInfo.inventory.items[SLOT_BOTTLE_1] = ITEM_HOT_SPRING_WATER;
        Interface_StartBottleTimer(60, 0);
        recomp_printf("[Save Anywhere gameplay probe] started hot spring water timer\n");
    }
    if (countdown_owner == play) {
        countdown_owner = NULL;
        Interface_StartTimer(TIMER_ID_MINIGAME_1, 45);
        recomp_printf("[Save Anywhere gameplay probe] started stock countdown\n");
    }
}

RECOMP_CALLBACK("*", recomp_on_init)
void sa_probe_register(void) {
    const SaParticipant participant = {
        .identity = 0x53515041, .schema = 1, .required = false,
        .capture = probe_capture, .validate = probe_validate, .restore = probe_restore,
    };
    if (!sa_register_participant_phased(SA_PARTICIPANT_PHASE_API, &participant, probe_verify)) {
        recomp_printf("[Save Anywhere gameplay probe] participant registration failed\n");
    }
}

RECOMP_CALLBACK("*", recomp_on_play_main)
void sa_probe_controls(PlayState* play) {
    const Input* input = CONTROLLER1(&play->state);
    observe_mechanic(play);
    if (failed_participant_attempts >= 2 && !attempted_flash && recomp_get_config_u32("flash_boundary") == 3) {
        attempted_flash = true;
        probe_async_flash(play);
        recomp_printf("[Save Anywhere gameplay probe] async flash request during recovery-required mode\n");
    }
    if (mechanic_combat && mechanic_owner == play && (input->rel.button & BTN_CRIGHT)) {
        const Player* p = GET_PLAYER(play);
        recomp_printf("[Save Anywhere gameplay probe] shot input=%u target=%d arrows=%d held=%d\n",
                      ++combat_shots, p->lockOnActor ? p->lockOnActor->id : -1,
                      AMMO(ITEM_BOW), p->heldItemAction);
    }
    if (recomp_get_config_u32("owl_save") && Message_GetState(&play->msgCtx) == TEXT_STATE_CHOICE) {
        Actor* actor = GET_PLAYER(play)->talkActor;
        if (actor && actor->update && actor->id == ACTOR_OBJ_WARPSTONE && owl_choice != play->msgCtx.choiceIndex) {
            owl_choice = play->msgCtx.choiceIndex;
            recomp_printf("[Save Anywhere gameplay probe] owl choice index=%d\n", owl_choice);
        }
    }
    if (recomp_get_config_u32("time_song") && play->msgCtx.ocarinaMode != previous_ocarina_mode) {
        previous_ocarina_mode = play->msgCtx.ocarinaMode;
        if (previous_ocarina_mode == OCARINA_MODE_PROCESS_SOT) {
            recomp_printf("[Save Anywhere gameplay probe] recognized time song\n");
        } else if (previous_ocarina_mode == OCARINA_MODE_PROCESS_DOUBLE_TIME) {
            recomp_printf("[Save Anywhere gameplay probe] recognized double song\n");
        } else if (previous_ocarina_mode == OCARINA_MODE_PROCESS_INVERTED_TIME) {
            recomp_printf("[Save Anywhere gameplay probe] recognized inverted song\n");
        }
    }
    const s32 bucket = osGetTime() >> 26;
    if (recomp_get_config_u32("countdown") && gSaveContext.timerStates[TIMER_ID_MINIGAME_1] == TIMER_STATE_COUNTING &&
        bucket != last_timer_sample) {
        last_timer_sample = bucket;
        recomp_printf("[Save Anywhere gameplay probe] timer sample clock=%u remaining=%u os=%d\n",
                      gSaveContext.save.time, (u32)gSaveContext.timerCurTimes[TIMER_ID_MINIGAME_1], last_timer_sample);
    }
    if (watched_chest >= 0 && play->sceneId == chest_scene && Flags_GetTreasure(play, watched_chest)) {
        recomp_printf("[Save Anywhere gameplay probe] opened chest flag=%d\n", watched_chest);
        watched_chest = -1;
        chest_opened = true;
    } else if (watched_chest >= 0 && play->sceneId == chest_scene && (input->press.button & BTN_A)) {
        Player* player = GET_PLAYER(play);
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_CHEST].first; actor; actor = actor->next) {
            if (actor != chest_subject || !actor->update) continue;
            Vec3f offset;
            Actor_OffsetOfPointInActorCoords(actor, &offset, &player->actor.world.pos);
            recomp_printf("[Save Anywhere gameplay probe] chest input offer=%d item=%d offset=%d,%d,%d bg=%d\n",
                          player->interactRangeActor == actor, player->getItemId, (s32)offset.x, (s32)offset.y,
                          (s32)offset.z, player->actor.floorBgId);
            break;
        }
    }
    if (chest_opened && chest_subject && play->sceneId == chest_scene) {
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_CHEST].first; actor; actor = actor->next) {
            if (actor != chest_subject || !actor->update) continue;
            const EnBox* chest = (const EnBox*)actor;
            if (chest->skelAnime.curFrame >= chest->skelAnime.endFrame) {
                recomp_printf("[Save Anywhere gameplay probe] chest opening animation settled\n");
                const s32 bg = chest->dyna.bgId;
                recomp_printf("[Save Anywhere gameplay probe] chest state type=%u item=%d update=%d open=%d parent=%d alpha=%u bg=%d bg_flags=%04x\n",
                              chest->type, chest->getItemId, actor->init == NULL, chest->actionFunc == EnBox_Open,
                              actor->parent != NULL, chest->alpha, bg,
                              bg >= 0 && bg < BG_ACTOR_MAX ? play->colCtx.dyna.bgActorFlags[bg] : 0);
                chest_subject = NULL;
            }
            break;
        }
    }
    if (watched_switch >= 0 && (Flags_GetSwitch(play, watched_switch) != 0) == watched_switch_set) {
        recomp_printf("[Save Anywhere gameplay probe] pressed floor switch flag=%d\n", watched_switch);
        watched_switch = -1;
    }
    const unsigned pickup = recomp_get_config_u32("fixed_pickup");
    const bool key = pickup == PICKUP_KEY;
    const unsigned pickup_flag = key ? PICKUP_KEY_FLAG : PICKUP_RUPEE_FLAG;
    const int pickup_scene = key ? SCENE_MITURIN : SCENE_00KEIKOKU;
    if (pickup_prepared && !pickup_taken && play->sceneId == pickup_scene &&
        Flags_GetCollectible(play, pickup_flag) && !gSaveContext.rupeeAccumulator && pickup_value(key) > pickup_initial_value) {
        pickup_taken = true;
        recomp_printf("[Save Anywhere gameplay probe] stock fixed pickup taken value=%d\n", pickup_value(key));
    }
    if (expected_room >= 0 && play->roomCtx.curRoom.num == expected_room && play->roomCtx.status == 0 &&
        play->roomCtx.prevRoom.num < 0) {
        recomp_printf("[Save Anywhere gameplay probe] completed shutter transition room=%d\n", expected_room);
        if (watched_lock >= 0 && Flags_GetSwitch(play, watched_lock) && DUNGEON_KEY_COUNT(gSaveContext.mapIndex) == 0) {
            recomp_printf("[Save Anywhere gameplay probe] consumed dungeon key for switch=%d\n", watched_lock);
        }
        watched_lock = -1;
        seek_keyed_shutter = recomp_get_config_u32("key_door");
        traversed_shutter = true;
        expected_room = -1;
        shutter_subject = NULL;
    } else if (expected_room >= 0 && (input->press.button & BTN_A)) {
        Player* player = GET_PLAYER(play);
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_DOOR].first; actor; actor = actor->next) {
            if (actor != shutter_subject || !actor->update) continue;
            Vec3f offset;
            Actor_OffsetOfPointInActorCoords(actor, &offset, &player->actor.world.pos);
            recomp_printf("[Save Anywhere gameplay probe] shutter input offer=%d type=%d direction=%d room=%d offset=%d,%d,%d\n",
                          player->doorActor == actor, player->doorType, func_808A0E28((DoorShutter*)actor, play),
                          play->roomCtx.curRoom.num, (s32)offset.x, (s32)offset.y, (s32)offset.z);
            break;
        }
    }
    const bool chord = CHECK_BTN_ALL(input->cur.button, BTN_L | BTN_R) &&
                       (input->press.button & (BTN_CUP | BTN_CDOWN | BTN_CLEFT | BTN_CRIGHT));
    if ((!chord && !prepare_interaction) ||
        gSaveContext.gameMode != GAMEMODE_NORMAL || play->transitionTrigger != TRANS_TRIGGER_OFF ||
        play->transitionMode != TRANS_MODE_OFF || play->sramCtx.status != 0) {
        return;
    }
    if (chord && (input->press.button & BTN_CLEFT)) {
        prepare_interaction = true;
        return;
    }
    if (prepare_interaction && (input->cur.button & (BTN_L | BTN_R | BTN_CLEFT))) return;
    if (chord && (input->press.button & BTN_CRIGHT)) {
        if (play->msgCtx.msgMode == MSGMODE_NONE && !Play_InCsMode(play) && gSaveContext.fileNum < 2) {
            recomp_do_autosave(play);
            recomp_printf("[Save Anywhere gameplay probe] completed native autosave scene=%d\n", play->sceneId);
        }
        return;
    }
    if (prepare_interaction) {
        prepare_interaction = false;
        Player* player = GET_PLAYER(play);
        if (pickup) {
            prepare_fixed_pickup(play, player, key);
            return;
        }
        const unsigned mechanic = recomp_get_config_u32("mechanic");
        if (mechanic) {
            prepare_mechanic(play, player, mechanic);
            return;
        }
        if (recomp_get_config_u32("knob_door")) {
            for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_DOOR].first; actor; actor = actor->next) {
                if (near_knob(play, player, actor)) return;
            }
            recomp_printf("[Save Anywhere gameplay probe] no eligible knob door in the current room\n");
            return;
        }
        if (recomp_get_config_u32("owl_save")) {
            for (unsigned category = 0; category < ACTORCAT_MAX; ++category) {
                for (Actor* actor = play->actorCtx.actorLists[category].first; actor; actor = actor->next) {
                    if (actor->id != ACTOR_OBJ_WARPSTONE || !actor->update || actor->init) continue;
                    const unsigned owl = OBJ_WARPSTONE_GET_OWL_WARP_ID(actor);
                    if (GET_OWL_STATUE_ACTIVATED(owl) && near_owl(play, player, actor)) {
                        recomp_printf("[Save Anywhere gameplay probe] positioned near owl\n");
                        return;
                    }
                    recomp_printf("[Save Anywhere gameplay probe] owl=%u active=%d room=%d\n",
                                  owl, GET_OWL_STATUE_ACTIVATED(owl) != 0, actor->room);
                }
            }
            recomp_printf("[Save Anywhere gameplay probe] no eligible owl in the current room\n");
            return;
        }
        const bool floor_switch = recomp_get_config_u32("floor_switch");
        if (recomp_get_config_u32("shutter") && !(floor_switch && traversed_shutter)) {
            for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_DOOR].first; actor; actor = actor->next) {
                if (near_shutter(play, player, actor)) return;
            }
            recomp_printf("[Save Anywhere gameplay probe] no eligible shutter in the current room\n");
            return;
        }
        if (floor_switch) {
            const unsigned requested_type = recomp_get_config_u32("floor_switch_type");
            const bool resettable = recomp_get_config_u32("floor_switch_resettable");
            for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_SWITCH].first; actor; actor = actor->next) {
                if (requested_type && OBJ_SWITCH_GET_TYPE(actor) != requested_type - 1) continue;
                if (resettable && OBJ_SWITCH_GET_SUBTYPE(actor) != OBJSWITCH_SUBTYPE_RESET) continue;
                if (near_floor_switch(play, player, actor)) {
                    recomp_printf("[Save Anywhere gameplay probe] positioned on switch flag=%d\n", watched_switch);
                    return;
                }
            }
            recomp_printf("[Save Anywhere gameplay probe] no eligible floor switch in the current room\n");
            return;
        }
        const unsigned chest_fixture = recomp_get_config_u32("chest_fixture");
        if (chest_opened && !chest_subject && chest_scene == play->sceneId) {
            Vec3f point = chest_approach;
            point.y += 15.0f;
            if (probe_floor(play, player, point, BGCHECK_SCENE, player->currentYaw)) {
                func_80839E74(player, play);
                recomp_printf("[Save Anywhere gameplay probe] positioned on safe ground after opening chest\n");
                chest_opened = false;
                return;
            }
        }
        const Vec3f previous = player->actor.world.pos;
        for (Actor* actor = play->actorCtx.actorLists[ACTORCAT_CHEST].first; actor; actor = actor->next) {
            if (actor->id != ACTOR_EN_BOX || !actor->update || actor->init ||
                (chest_fixture && ENBOX_GET_CHEST_FLAG(actor) != chest_fixture - 1) ||
                Flags_GetTreasure(play, ENBOX_GET_CHEST_FLAG(actor)) ||
                ENBOX_GET_ITEM(actor) == GI_NONE || ENBOX_GET_ITEM(actor) == GI_STRAY_FAIRY ||
                (ENBOX_GET_TYPE(actor) != ENBOX_TYPE_BIG && ENBOX_GET_TYPE(actor) != ENBOX_TYPE_BIG_ORNATE &&
                 ENBOX_GET_TYPE(actor) != ENBOX_TYPE_SMALL) ||
                !near_chest(play, player, actor)) {
                continue;
            }
            watched_chest = ENBOX_GET_CHEST_FLAG(actor);
            chest_subject = actor;
            chest_scene = play->sceneId;
            chest_approach = previous;
            recomp_printf("[Save Anywhere gameplay probe] positioned near chest flag=%d\n", watched_chest);
            return;
        }
        recomp_printf("[Save Anywhere gameplay probe] no eligible chest in the current room\n");
        return;
    }

    const bool target = (input->press.button & BTN_CUP) != 0;
    const unsigned entrance = target ? recomp_get_config_u32("entrance") :
        play->sceneId == SCENE_CLOCKTOWER ? ENTRANCE(NORTH_CLOCK_TOWN, 0) : ENTRANCE(SOUTH_CLOCK_TOWN, 0);
    const unsigned form = recomp_get_config_u32("form");
    const unsigned day = recomp_get_config_u32("day");
    const unsigned clock = recomp_get_config_u32("clock");
    if (entrance >= ENTR_SCENE_MAX * 0x200 || form < PLAYER_FORM_GORON || form >= PLAYER_FORM_MAX ||
        day < 1 || day > 3 || clock > 0xffff) {
        return;
    }
    if (target) {
        watched_chest = -1;
        chest_subject = NULL;
        chest_opened = false;
        prepare_interaction = false;
        expected_room = -1;
        shutter_subject = NULL;
        seek_keyed_shutter = false;
        traversed_shutter = false;
        watched_lock = -1;
        owl_choice = -1;
        const unsigned chest_fixture = recomp_get_config_u32("chest_fixture");
        const s16 destination = Play_GetOriginalSceneId(Entrance_GetSceneIdAbsolute(entrance));
        if (chest_fixture && chest_fixture <= 32 && destination >= 0 && destination < SCENE_MAX &&
            destination != Play_GetOriginalSceneId(play->sceneId)) {
            gSaveContext.cycleSceneFlags[destination].chest &= ~(1u << (chest_fixture - 1));
        }
        if (pickup == PICKUP_RUPEE && destination == SCENE_00KEIKOKU) {
            gSaveContext.cycleSceneFlags[destination].collectible &= ~(1u << PICKUP_RUPEE_FLAG);
            gSaveContext.save.saveInfo.playerData.rupees = 20;
        }
        if (key && destination == SCENE_MITURIN) {
            gSaveContext.cycleSceneFlags[destination].collectible &= ~(1u << PICKUP_KEY_FLAG);
        }
        gSaveContext.save.playerForm = form;
        // Stock sets this when Link first enters Clock Town and checks it on regular save loads.
        gSaveContext.save.isFirstCycle = true;
        gSaveContext.save.day = day;
        gSaveContext.save.eventDayCount = day;
        gSaveContext.save.time = clock;
        gSaveContext.save.timeSpeedOffset = recomp_get_config_u32("slow") ? -2 : 0;
        gSaveContext.save.isNight = clock < CLOCK_TIME(6, 0) || clock >= CLOCK_TIME(18, 0);
        gSaveContext.save.equippedMask = PLAYER_MASK_NONE;
        if (recomp_get_config_u32("owl_save")) Sram_ActivateOwl(OWL_WARP_CLOCK_TOWN);
        if (recomp_get_config_u32("time_song")) {
            INV_CONTENT(ITEM_OCARINA_OF_TIME) = ITEM_OCARINA_OF_TIME;
            SET_QUEST_ITEM(QUEST_SONG_TIME);
            BUTTON_ITEM_EQUIP(0, EQUIP_SLOT_C_DOWN) = ITEM_OCARINA_OF_TIME;
            C_SLOT_EQUIP(0, EQUIP_SLOT_C_DOWN) = SLOT_OCARINA;
        }
        hot_water_fixture = recomp_get_config_u32("hot_water");
        // Start after the one-time arrival presentations so the harness can exercise play.
        SET_WEEKEVENTREG(WEEKEVENTREG_ENTERED_WOODFALL_TEMPLE);
        SET_WEEKEVENTREG(WEEKEVENTREG_ENTERED_SNOWHEAD_TEMPLE);
        SET_WEEKEVENTREG(WEEKEVENTREG_ENTERED_STONE_TOWER_TEMPLE);
        SET_WEEKEVENTREG(WEEKEVENTREG_ENTERED_STONE_TOWER_TEMPLE_INVERTED);
    }
    ++probe_sequence;
    gSaveContext.respawnFlag = 0;
    const unsigned mechanic = recomp_get_config_u32("mechanic");
    if (target && mechanic) {
        if (form == PLAYER_FORM_HUMAN) {
            SET_EQUIP_VALUE(EQUIP_TYPE_SWORD, EQUIP_VALUE_SWORD_GILDED);
            BUTTON_ITEM_EQUIP(0, EQUIP_SLOT_B) = ITEM_SWORD_GILDED;
        }
        gSaveContext.save.saveInfo.playerData.healthCapacity = 0xA0;
        gSaveContext.save.saveInfo.playerData.health = 0xA0;
        RespawnData* r = &gSaveContext.respawn[RESPAWN_MODE_RETURN];
        bzero(r, sizeof(*r));
        r->entrance = entrance;
        r->playerParams = PLAYER_PARAMS(0xff, PLAYER_INITMODE_D);
        gSaveContext.respawnFlag = RESPAWN_MODE_RETURN + 1;
        if (mechanic == MECHANIC_CRYSTAL) {
            r->roomIndex = 1;
            r->pos = (Vec3f){555, 0, -1690};
            gSaveContext.cycleSceneFlags[SCENE_INISIE_N].switch0 &= ~(1u << 24);
        } else if (mechanic == MECHANIC_COMBAT) {
            r->roomIndex = 10;
            r->pos = (Vec3f){810, 0, -2250};
        } else if (mechanic == MECHANIC_BLOCK) {
            r->roomIndex = 0;
            r->pos = (Vec3f){0, 0, 1931};
        } else {
            r->roomIndex = 0;
            r->pos = (Vec3f){0, 90, 746};
        }
        if (mechanic == MECHANIC_COMBAT || mechanic == MECHANIC_EYE) {
            INV_CONTENT(ITEM_BOW) = ITEM_BOW;
            Inventory_ChangeUpgrade(UPG_QUIVER, 1);
            AMMO(ITEM_BOW) = 30;
            BUTTON_ITEM_EQUIP(0, EQUIP_SLOT_C_RIGHT) = ITEM_BOW;
            C_SLOT_EQUIP(0, EQUIP_SLOT_C_RIGHT) = SLOT_BOW;
        }
        if (mechanic == MECHANIC_EYE) gSaveContext.cycleSceneFlags[SCENE_INISIE_N].switch0 &= ~(1u << EYE_FIXTURE_FLAG);
    }
    gSaveContext.nextCutsceneIndex = 0xFFEF;
    gSaveContext.save.cutsceneIndex = 0;
    gSaveContext.showTitleCard = false;
    play->nextEntrance = entrance;
    play->transitionType = TRANS_TYPE_FADE_BLACK_FAST;
    play->transitionTrigger = TRANS_TRIGGER_START;
    recomp_printf("[Save Anywhere gameplay probe] requested entrance=%04x form=%u day=%u tick=%u\n",
                  entrance, form, day, clock);
}
