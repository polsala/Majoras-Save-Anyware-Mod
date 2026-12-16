// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_GAME_H
#define SA_GAME_H

#include "sa_participant.h"

typedef u8 SaPlayerAction;

typedef struct SaActorRecord {
    u8 origin;
    u8 ordinal;
    s16 id;
    u16 params;
    Vec3s placement;
    Vec3s rotation;
    u8 state;
    u8 detail;
    Vec3f position;
} SaActorRecord;

enum {
    SA_ACTOR_SETUP,
    SA_ACTOR_TRANSITION
};

enum {
    SA_ACTOR_CHEST_CLOSED = 1,
    SA_ACTOR_CHEST_OPEN,
    SA_ACTOR_DOOR_READY,
    SA_ACTOR_SHUTTER_FREE,
    SA_ACTOR_SHUTTER_CLEAR,
    SA_ACTOR_SHUTTER_LOCKED,
    SA_ACTOR_SHUTTER_SWITCH_OFF,
    SA_ACTOR_SHUTTER_SWITCH_ON,
    SA_ACTOR_BLOCK_RESTING,
    SA_ACTOR_ITEM_AVAILABLE,
    SA_ACTOR_ITEM_TAKEN,
    SA_ACTOR_SWITCH_UP,
    SA_ACTOR_SWITCH_DOWN,
    SA_ACTOR_LIFT_WAIT,
    SA_ACTOR_LIFT_TRAVEL,
    SA_ACTOR_REBUILT
};

static inline bool sa_setup_actor(s16 id) {
    return id == ACTOR_EN_BOX || id == ACTOR_EN_DOOR || id == ACTOR_OBJ_OSHIHIKI ||
           id == ACTOR_EN_ITEM00 || id == ACTOR_OBJ_SWITCH || id == ACTOR_BG_F40_FLIFT;
}

static inline unsigned sa_actor_rebuild_flag(s16 id) {
    return id == ACTOR_EN_ITEM00 ? SA_WORLD_OTHER_REBUILD : SA_WORLD_PUZZLES_REBUILD;
}

enum { SA_CHEST_PLAYER_PARENT = 1, SA_LIFT_DOWN = 0x80, SA_LIFT_TIMER_MASK = 0x7f };

typedef struct SaWorld {
    u16 count;
    u8 coverage;
    bool present;
    SaActorRecord records[SA_ACTOR_CAPACITY];
} SaWorld;

typedef struct SaCheckpoint {
    Save save;
    CycleSceneFlags cycle[120];
    ActorContextSceneFlags flags;
    RespawnData respawn[RESPAWN_MODE_MAX];
    u8 eventInf[8];
    u8 picto[PICTO_PHOTO_COMPRESSED_SIZE];
    s16 scene;
    u8 room;
    u8 rooms;
    s16 spawn;
    s16 timeSpeed;
    u16 skyboxTime;
    s16 magicCapacity;
    u8 dogIsLost;
    u8 masksOnMoon[27];
    s16 jinx;
    s16 yaw;
    Vec3s shapeRotation;
    Vec3s worldRotation;
    Vec3f position;
    bool on_foot_movement;
    u8 player_action;
    Vec3f previous_position;
    Vec3f velocity;
    f32 linear_velocity;
    f32 actor_speed;
    SaWorld world;
    u16 bottle_centiseconds[BOTTLE_MAX];
    SaParticipants participants;
    bool environment_saved;
    u8 weather_mode;
    u16 scene_time_speed;
    u32 rng;
    bool dynamic_floor;
    u8 floor_origin;
    u8 floor_ordinal;
} SaCheckpoint;

typedef enum SaSafety { SAFE, SAFE_WITH_LIMITATIONS, DEFERRED, UNSUPPORTED, FAILED } SaSafety;

SaSafety sa_policy(PlayState* play, const char** reason);
int sa_identity(u8* out);
SaPlayerAction sa_player_action(const Player* player);
int sa_world_capture(PlayState* play, SaWorld* world);
int sa_world_valid(const SaWorld* world);
int sa_world_reconcile(PlayState* play, const SaWorld* world);
int sa_world_verify(PlayState* play, const SaWorld* world, bool simulated);
int sa_world_flags_verify(PlayState* play, const SaWorld* world, const ActorContextSceneFlags* flags);
int sa_world_floor_capture(PlayState* play, SaCheckpoint* snapshot);
const DynaPolyActor* sa_world_floor(PlayState* play, const SaCheckpoint* snapshot);
void sa_capture(PlayState* play, SaCheckpoint* snapshot);
int sa_checkpoint_valid(const SaCheckpoint* snapshot);
int sa_checkpoint_codec(SaCheckpoint* snapshot, u8* data, unsigned size, int reading);
void sa_restore_core(const SaCheckpoint* snapshot);
void sa_restore_bottles(const SaCheckpoint* snapshot);
void sa_restore_flags(PlayState* play, const SaCheckpoint* snapshot);
int sa_find_floor(PlayState* play, Player* player, const Vec3f* point, const DynaPolyActor* support,
                  CollisionPoly** poly, float* height, s32* floor_bg);
u32 sa_payload_digest(const u8* data, unsigned size);
void sa_report(const char* message, bool always);
unsigned sa_elapsed_us(OSTime start);
int sa_profile_is(const u8* expected);
int sa_restore_active(void);
int sa_restore_simulating(const PlayState* play);
void sa_restore_prepare(PlayState* play, u8* response, const u8* profile, u32 operation, u32 session);
void sa_restore_frame(PlayState* play, u32 session);
bool sa_restore_cancel(void);
void sa_restore_recover(PlayState* play, u32 session, bool return_to_title);
void sa_restore_after_update(PlayState* play);
void sa_restore_protect_autosave(PlayState* play);
void sa_progress(const char* message);
void sa_clear_notification(void);
void sa_restore_destroy(GameState* state, u32 session);
const char* sa_scene_name(s16 scene);

typedef enum SaAction {
    SA_UI_CLOSE = 1, SA_UI_SELECT, SA_UI_SAVE, SA_UI_LOAD, SA_UI_QUICK_SAVE, SA_UI_QUICK_LOAD,
    SA_UI_EDIT, SA_UI_PROTECT, SA_UI_DELETE, SA_UI_CONFIRM, SA_UI_CANCEL, SA_UI_REFRESH,
    SA_UI_RETRY_RECOVERY, SA_UI_RETURN_TITLE
} SaAction;

void sa_request(SaAction action, unsigned slot, const char* name, const char* description);
void sa_ui_init(void);
void sa_ui_open(void);
void sa_ui_close(void);
int sa_ui_visible(void);
void sa_ui_status(const char* status);
void sa_ui_slots(const u8* rows, unsigned active_slot);
void sa_ui_notify(const char* status);
void sa_ui_expire(void);
void sa_ui_confirm(const char* question, const u8* quick_metadata);
void sa_ui_close_confirm(void);
void sa_ui_recovery(const char* detail, bool can_retry, bool can_return);

#endif
