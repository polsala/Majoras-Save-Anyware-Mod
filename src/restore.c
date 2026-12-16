// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_game.h"
#include "sa_restore.h"
#include "modding.h"
#include "recompconfig.h"
#include "recomputils.h"
#ifndef SA_PRODUCTION_ABI
#include "regs.h"
#include "sys_flashrom.h"
#include "libc64/sprintf.h"
#include "libc64/qrand.h"
#include "overlays/kaleido_scope/ovl_kaleido_scope/z_kaleido_scope.h"
#endif

RECOMP_IMPORT("*", void recomp_reset_autosave_timer(void));
int save_anywhere_storage(unsigned command, const unsigned char* original, u8* wire);
void Play_UpdateTransition(PlayState* play);
void func_80839E74(Player* player, PlayState* play);
void func_8083A794(Player* player, PlayState* play);
void func_8083B0E4(PlayState* play, Player* player, s16 yaw);
s32 SysFlashrom_IsInit(void);
s32 SysFlashrom_ReadData(void* buffer, u32 page, u32 count);
s32 SysFlashrom_AwaitResult(void);

/* The two images and their canonical payloads live until the handoff terminates. */
static struct {
    SaRestoreState state;
    PlayState* owner;
    u32 operation;
    u32 generation;
    OSTime started;
    OSTime deadline;
    u8 identity[SA_ID_SIZE];
    const u8* profile; /* Main owns this immutable buffer until the restore terminates. */
    SaCheckpoint target;
    SaCheckpoint recovery;
    SaCheckpoint observed;
    u8 expected[2][SA_PAYLOAD_MAX];
    u8 actual[SA_PAYLOAD_MAX];
    unsigned size[2];
    u32 digest[2];
    u32 snapshot[2];
    s16 saved_pause;
    s16 saved_timer_pause;
    PauseContext* environment_pause;
    PauseContext* draw_timer_pause;
    PlayState* hud_owner;
    u16 saved_hud;
    bool unsafe_room;
    unsigned scene_command_depth;
    bool time_setting_applied;
    unsigned simulation_start;
    unsigned actor_updates;
    unsigned time_updates;
    unsigned stable_updates;
    OSTime bottle_start;
    u16 expected_tick;
    u16 expected_skybox;
    bool retried;
    bool title_dispatch;
} restore;

static _Alignas(16) u8 flash_snapshot[SA_FLASH_SIZE];
static u8 backup_wire[SA_WIRE_SIZE];
static bool backup_pending;

static SaPlayerAction desired_action(const SaCheckpoint* s) {
    return s->player_action ? s->player_action : s->on_foot_movement ? SA_PLAYER_MOVE : SA_PLAYER_STAND;
}

/* The pinned runtime schedules guest code one thread at a time. Its
 * semaphore handoff orders accesses made by the gameplay and FlashROM guests.
 * The native save thread consumes a separate buffer under the runtime's lock.
 * Journal admission before osStartThread, and keep it through AwaitResult:
 * the stock SRAM status cannot represent every outstanding stock request. */
static SaFlashGuard flash_guard;
static FlashromRequest* refused_request;

RECOMP_HOOK("SysFlashrom_WriteDataAsync")
void sa_flash_request(u8* buffer, u32 page, u32 count) {
    if (SysFlashrom_IsInit()) {
        sa_flash_submit(&flash_guard);
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] native flash admission=%d page=%u count=%u phase=%d\n",
                          flash_guard.request, page, count, restore.state.phase);
        }
    }
}

RECOMP_HOOK_RETURN("SysFlashrom_AwaitResult")
void sa_flash_joined(void) {
    if (flash_guard.request != SA_FLASH_NONE && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] native flash guest completed admission=%d phase=%d\n",
                      flash_guard.request, restore.state.phase);
    }
    flash_guard.request = SA_FLASH_NONE;
}

static void join_refused_flash_request(void) {
    /* A rejected asynchronous request may outlive the SramContext that
     * submitted it. Join the worker before discarding that context. */
    if (flash_guard.request == SA_FLASH_REFUSED) {
        SysFlashrom_AwaitResult();
    }
}

int sa_restore_active(void) {
    return restore.state.phase != SA_RESTORE_IDLE;
}

int sa_restore_simulating(const PlayState* play) {
    return restore.state.phase == SA_RESTORE_STABILIZE && restore.owner == play;
}

enum { SA_FLASH_REFUSED_TYPE = 0 }; /* Stock worker dispatches only types 1 and 2. */

RECOMP_HOOK("SysFlashrom_ThreadEntry")
void sa_flash_worker_begin(void* argument) {
    FlashromRequest* request = argument;
    if (request->requestType == FLASHROM_REQUEST_WRITE && !sa_flash_may_write(&flash_guard)) {
        refused_request = request;
        request->requestType = SA_FLASH_REFUSED_TYPE;
        request->response = -1;
    }
}

RECOMP_HOOK_RETURN("SysFlashrom_ThreadEntry")
void sa_flash_worker_end(void) {
    FlashromRequest* request = refused_request;
    if (request) {
        refused_request = NULL;
        osSendMesg(&request->messageQueue, (OSMesg)request->response, OS_MESG_BLOCK);
    }
}

static const SaCheckpoint* desired(void) {
    return restore.state.rolling_back ? &restore.recovery : &restore.target;
}

static void required(const char* stage) {
    recomp_printf("[Save Anywhere] op=%u recovery required at %s\n", restore.operation, stage);
    char detail[240];
    sprintf(detail, "Operation %u failed during %s. Check the game console for details.", restore.operation, stage);
    const bool running = restore.owner && restore.owner->state.running && flash_guard.inhibited;
    sa_ui_recovery(detail, running && !restore.retried, running);
    sa_clear_notification();
}

static unsigned first_difference(const u8* a, const u8* b, unsigned size);

static int belongs_to_profile(void) {
    u8 identity[SA_ID_SIZE];
    return sa_identity(identity) && first_difference(identity, restore.identity, SA_ID_SIZE) == SA_ID_SIZE && sa_profile_is(restore.profile);
}

static void abort_backup(const char* reason) {
    restore.state.phase = SA_RESTORE_IDLE;
    restore.owner = NULL;
    flash_guard.inhibited = 0;
    sa_report(reason, true);
}

bool sa_restore_cancel(void) {
    if (restore.state.phase != SA_RESTORE_BACKUP) {
        return false;
    }
    abort_backup("Load canceled before changing gameplay.");
    return true;
}

static void start_transition(PlayState* play) {
    if (flash_guard.inhibited) join_refused_flash_request();
    if (!sa_flash_begin(&flash_guard)) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] restore admission delayed by outstanding original flash request\n");
        }
        sa_report("Wait for the original game save to finish before loading.", true);
        return;
    }
    if (!sa_restore_step(&restore.state, SA_RESTORE_START)) {
        if (!sa_restore_active()) flash_guard.inhibited = 0;
        return;
    }
    restore.owner = play;
    restore.deadline = osGetTime() + OS_SEC_TO_CYCLES(3);
    const s32 old_entrance = gSaveContext.save.entrance;
    const u16 old_next = play->nextEntrance;
    const u8 old_trigger = play->transitionTrigger;
    const u8 old_mode = play->transitionMode;
    play->nextEntrance = desired()->save.entrance;
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->transitionMode = TRANS_MODE_INSTANT;
    // Run only the transition dispatcher. Its normal caller continues into actor and SRAM updates.
    Play_UpdateTransition(play);
    if (play->state.running) {
        gSaveContext.save.entrance = old_entrance;
        play->nextEntrance = old_next;
        play->transitionTrigger = old_trigger;
        play->transitionMode = old_mode;
        sa_restore_step(&restore.state, SA_RESTORE_TRANSITION_FAILED);
        if (sa_restore_active()) {
            required("rollback transition");
        } else {
            flash_guard.inhibited = 0;
            sa_report("The scene transition did not start. Gameplay has resumed.", true);
        }
    }
}

void sa_restore_prepare(PlayState* play, u8* response, const u8* profile, u32 operation, u32 session) {
    SaCheckpoint* target = &restore.target;
    const unsigned size = sa_get(response + SA_SIZE, 4);
    if (sa_restore_active() || size == 0 || size > SA_PAYLOAD_MAX ||
        !sa_checkpoint_codec(target, response + SA_DATA, size, true) || !sa_checkpoint_valid(target) ||
        target->scene != (s16)sa_get(response + SA_SCENE, 2) || target->room != response[SA_ROOM] ||
        target->save.day != response[SA_DAY] || target->save.time != sa_get(response + SA_CLOCK, 2) ||
        target->save.playerForm != response[SA_FORM] ||
        response[SA_FIDELITY] != (target->on_foot_movement ? SA_FIDELITY_LOCOMOTION : SA_FIDELITY_REBUILT) ||
        target->save.saveInfo.playerData.health != (s16)sa_get(response + SA_HEALTH, 2)) {
        sa_report("The checkpoint contains incompatible gameplay state.", true);
        return;
    }
    if (!sa_participants_validate(&target->participants)) {
        sa_report("The checkpoint needs compatible state from another mod.", true);
        return;
    }
    const char* reason;
    if (sa_policy(play, &reason) != SAFE_WITH_LIMITATIONS) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] op=%u recovery capture deferred scene=%d: %s\n", operation, play->sceneId, reason);
        }
        sa_report(reason, true);
        return;
    }
    CollisionPoly* floor;
    f32 height;
    s32 floor_bg;
    SaCheckpoint* recovery = &restore.recovery;
    sa_capture(play, recovery);
    if (!sa_world_capture(play, &recovery->world) || !sa_world_floor_capture(play, recovery) ||
        !sa_participants_capture(play, &recovery->participants) || !sa_checkpoint_valid(recovery) ||
        !sa_find_floor(play, GET_PLAYER(play), &recovery->position, sa_world_floor(play, recovery),
                       &floor, &height, &floor_bg)) {
        sa_report("The current room or floor could not be verified for rollback.", true);
        return;
    }
    restore.size[1] = sa_checkpoint_codec(recovery, restore.expected[1], SA_PAYLOAD_MAX, false);
    if (!restore.size[1] || !sa_checkpoint_codec(&restore.observed, restore.expected[1], restore.size[1], true) ||
        !sa_checkpoint_valid(&restore.observed) || !sa_identity(restore.identity)) {
        sa_report("Could not prepare a verified recovery checkpoint.", true);
        return;
    }
    restore.profile = profile;
    if (!belongs_to_profile()) {
        sa_report("The original save profile changed before restoration.", true);
        return;
    }
    restore.size[0] = sa_checkpoint_codec(target, restore.expected[0], SA_PAYLOAD_MAX, false);
    if (!restore.size[0]) {
        sa_report("The checkpoint could not be normalized for verification.", true);
        return;
    }
    restore.digest[0] = sa_payload_digest(restore.expected[0], restore.size[0]);
    restore.digest[1] = sa_payload_digest(restore.expected[1], restore.size[1]);
    restore.snapshot[0] = sa_get(response + SA_GENERATION, 4);
    restore.snapshot[1] = sa_get(response + SA_GENERATION + 4, 4);
    restore.generation = session;
    restore.retried = false;
    restore.operation = operation;
    restore.started = osGetTime();
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] op=%u prepared from scene=%d room=%d tick=%u to scene=%d room=%d tick=%u\n",
                      operation, recovery->scene, recovery->room, recovery->save.time,
                      target->scene, target->room, target->save.time);
    }
    sa_ui_close();
    if (backup_pending || !sa_flash_begin(&flash_guard)) {
        if (recomp_get_config_u32("diagnostics") && flash_guard.request == SA_FLASH_ACCEPTED) {
            recomp_printf("[Save Anywhere] restore admission delayed by outstanding original flash request\n");
        }
        sa_report("Load canceled. Wait for the original game save or recovery backup to finish.", true);
        return;
    }
    restore.state.phase = SA_RESTORE_BACKUP;
    restore.owner = play;
    restore.deadline = osGetTime() + OS_SEC_TO_CYCLES(3);
    sa_progress("Protecting the original game save…");
    // The pinned runtime copies these pages under its save-buffer mutex.
    // Closed guest admission keeps the memory image stable while the host
    // verifies that the native file contains the same committed image.
    if (SysFlashrom_ReadData(flash_snapshot, 0, SA_FLASH_SIZE / 128) != 0) {
        abort_backup("Load canceled. The original FlashROM could not be read.");
        return;
    }
    Lib_MemCpy(backup_wire + SA_ID, restore.identity, SA_ID_SIZE);
    Lib_MemCpy(backup_wire + SA_GENERATION, response + SA_GENERATION, 8);
    unsigned path_size = 1;
    while (profile[path_size - 1]) {
        ++path_size;
    }
    sa_put(backup_wire + SA_PATH_SIZE, 4, path_size);
    sa_put(backup_wire + SA_OPERATION, 4, operation);
    sa_put(backup_wire + SA_SESSION, 4, session);
    sa_put(backup_wire + SA_PROTOCOL, 4, SA_PROTOCOL_MAGIC);
    sa_put(backup_wire + SA_DATA, 4, (uintptr_t)flash_snapshot);
    if (save_anywhere_storage(SA_NATIVE_BACKUP, profile, backup_wire) != SA_OK) {
        abort_backup("Load canceled. The native recovery backup could not start.");
        return;
    }
    backup_pending = true;
}

static void release_autosave_guard(GameState* state) {
    if (restore.hud_owner && state == &restore.hud_owner->state) {
        gSaveContext.hudVisibility = restore.saved_hud;
        restore.hud_owner = NULL;
    }
}

void sa_restore_destroy(GameState* state, u32 session) {
    release_autosave_guard(state);
    if (restore.state.phase == SA_RESTORE_BACKUP) {
        abort_backup("Load canceled because gameplay changed before restoration.");
        return;
    }
    if (restore.state.phase == SA_RESTORE_TITLE && restore.owner && state == &restore.owner->state &&
        !state->running && gSaveContext.save.entrance == -1) {
        restore.owner = NULL;
        return;
    }
    if (restore.state.phase == SA_RESTORE_REQUIRED) {
        restore.owner = NULL;
        return;
    }
    if (restore.state.phase == SA_RESTORE_DESTROY && restore.owner && state == &restore.owner->state &&
        !state->running && gSaveContext.save.entrance == desired()->save.entrance && session == restore.generation + 1) {
        restore.owner = NULL;
        restore.generation = session;
        sa_restore_step(&restore.state, SA_RESTORE_DESTROYED);
    } else if (sa_restore_active() && restore.state.phase != SA_RESTORE_REQUIRED) {
        restore.owner = NULL;
        sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
        required("unexpected gameplay destruction");
    }
}

void sa_restore_recover(PlayState* play, u32 session, bool return_to_title) {
    if (restore.state.phase != SA_RESTORE_REQUIRED || restore.owner != play || session != restore.generation ||
        !play->state.running || !flash_guard.inhibited) {
        return;
    }
    if (!return_to_title) {
        if (!restore.retried && belongs_to_profile() && sa_restore_step(&restore.state, SA_RESTORE_RETRY_RECOVERY)) {
            restore.retried = true;
            sa_ui_close();
            sa_progress("Retrying the previous location…");
        }
        return;
    }
    join_refused_flash_request();
    sa_restore_step(&restore.state, SA_RESTORE_RETURN_TITLE);
    restore.title_dispatch = false;
    restore.deadline = osGetTime() + OS_SEC_TO_CYCLES(3);
    play->nextEntrance = ENTRANCE(SOUTH_CLOCK_TOWN, 0);
    play->transitionTrigger = TRANS_TRIGGER_START;
    play->transitionMode = TRANS_MODE_INSTANT;
    Play_UpdateTransition(play);
    if (play->state.running) {
        sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
        required("return to title");
    } else {
        // The dispatcher copies a u16 entrance. Play_Init uses a signed sentinel
        // in Save, which must be set after the dispatcher has stopped this state.
        gSaveContext.save.entrance = -1;
        sa_ui_close();
    }
}

RECOMP_CALLBACK("*", recomp_on_play_init)
void sa_before_init(PlayState* play) {
    if (restore.state.phase == SA_RESTORE_TITLE && gSaveContext.save.entrance == -1) {
        gSaveContext.respawnFlag = 0;
        restore.title_dispatch = true;
        return;
    }
    if (restore.state.phase != SA_RESTORE_INIT) {
        return;
    }
    if (osGetTime() > restore.deadline || gSaveContext.save.entrance != desired()->save.entrance || !belongs_to_profile()) {
        sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
        required("unexpected gameplay initialization");
        return;
    }
    sa_restore_step(&restore.state, SA_RESTORE_INITIALIZING);
    restore.owner = play;
    restore.unsafe_room = false;
    restore.scene_command_depth = 0;
    restore.time_setting_applied = false;
    const SaCheckpoint* s = desired();
    sa_restore_core(s);
    sa_restore_bottles(s);
    gSaveContext.nextDayTime = NEXT_TIME_NONE;
    // The pinned Play_Init treats zero as a normal scene with no entry
    // cutscene and skips its native load-time entrance rewrites.
    gSaveContext.nextCutsceneIndex = 0;
    gSaveContext.cutsceneTrigger = 0;
    gSaveContext.showTitleCard = false;
    gSaveContext.entranceSpeed = 0.0f;
    gSaveContext.entranceSound = 0;
    gSaveContext.sunsSongState = SUNSSONG_INACTIVE;
    gSaveContext.retainWeatherMode = false;
    gSaveContext.dogParams = 0;
    gSaveContext.unk_1014 = 0;
    gSaveContext.screenScaleFlag = false;
    gSaveContext.envHazardTextTriggerFlags = 0;
    gWeatherMode = s->environment_saved ? s->weather_mode : WEATHER_MODE_CLEAR;
    gSaveContext.nextTransitionType = TRANS_TYPE_INSTANT;
    Lib_MemCpy(gSaveContext.respawn, (void*)s->respawn, sizeof(s->respawn));
    RespawnData* r = &gSaveContext.respawn[RESPAWN_MODE_RETURN];
    r->entrance = s->save.entrance;
    r->roomIndex = s->room;
    r->pos = s->position;
    r->yaw = s->shapeRotation.y;
    r->playerParams = PLAYER_PARAMS(0xff, PLAYER_INITMODE_D);
    r->tempSwitchFlags = s->flags.switches[2];
    r->unk_18 = s->flags.collectible[1];
    r->tempCollectFlags = s->flags.collectible[2];
    gSaveContext.respawnFlag = RESPAWN_MODE_RETURN + 1;
}

static int initializing(PlayState* play) {
    return restore.state.phase == SA_RESTORE_WORLD && restore.owner == play;
}

static void restore_clock(PlayState* play, const SaCheckpoint* s) {
    gSaveContext.save.time = s->save.time;
    gSaveContext.skyboxTime = s->skyboxTime;
    gSaveContext.save.isNight = s->save.isNight;
    R_TIME_SPEED = s->timeSpeed;
    if (s->environment_saved) {
        play->envCtx.sceneTimeSpeed = s->scene_time_speed;
    }
}

/* Return hooks see the guest registers at function exit. Pair only the
 * initialization calls that belonged to this PlayState on entry. */
RECOMP_HOOK("Scene_CommandTimeSettings")
void sa_before_time_settings(PlayState* play, SceneCmd* command) {
    restore.time_setting_applied = initializing(play);
}

RECOMP_HOOK_RETURN("Scene_CommandTimeSettings")
void sa_after_time_settings(void) {
    if (restore.time_setting_applied) {
        restore.time_setting_applied = false;
        restore_clock(restore.owner, desired());
    }
}

RECOMP_HOOK("Scene_ExecuteCommands")
void sa_before_scene_commands(PlayState* play, SceneCmd* commands) {
    if (initializing(play)) ++restore.scene_command_depth;
}

RECOMP_HOOK_RETURN("Scene_ExecuteCommands")
void sa_after_scene_commands(void) {
    if (restore.scene_command_depth) {
        --restore.scene_command_depth;
        /* Room commands may preset the skybox again before their actors initialize. */
        restore_clock(restore.owner, desired());
    }
}

static void restore_save_mirror(const SaCheckpoint* s) {
    const SaveInfo* saved = &s->save.saveInfo;
    SaveInfo* live = &gSaveContext.save.saveInfo;
    // Interface_Init refreshes this save mirror from cycle flags even on a same-day load.
    // A checkpoint can be newer than that mirror, for example after unlocking a dungeon door.
    for (unsigned i = 0; i < ARRAY_COUNT(live->permanentSceneFlags); ++i) {
        PermanentSceneFlags* flags = &live->permanentSceneFlags[i];
        const PermanentSceneFlags* checkpoint = &saved->permanentSceneFlags[i];
        flags->chest = checkpoint->chest;
        flags->switch0 = checkpoint->switch0;
        flags->switch1 = checkpoint->switch1;
        flags->clearedRoom = checkpoint->clearedRoom;
        flags->collectible = checkpoint->collectible;
    }
}

RECOMP_HOOK("Room_AllocateAndLoad")
void sa_check_room(PlayState* play, RoomContext* room) {
    if (initializing(play)) {
        const SaCheckpoint* s = desired();
        if (play->sceneId != s->scene || play->numRooms != s->rooms || s->room >= play->numRooms) {
            // Let the engine finish using the trusted entrance's room, then reject the attempt.
            gSaveContext.respawnFlag = 0;
            restore.unsafe_room = true;
        }
        restore_clock(play, s);
    }
}

RECOMP_HOOK("Actor_SpawnEntry")
void sa_before_player_spawn(ActorContext* context, ActorEntry* entry, PlayState* play) {
    // Actor_InitContext zeroes its context and populates cycle flags before this call.
    // Player_Init can itself spawn children, so waiting until Actor_InitContext returns is too late.
    if (initializing(play) && !restore.unsafe_room && context == &play->actorCtx && entry == play->linkActorEntry) {
        sa_restore_flags(play, desired());
    }
}

RECOMP_HOOK("EnGakufu_Init")
void sa_seed_wall_song_distance(Actor* actor, PlayState* play) {
    if (restore.owner == play && (restore.state.phase == SA_RESTORE_WORLD || restore.state.phase == SA_RESTORE_VERIFY)) {
        /* The song wall reads this cache before Actor_UpdateActor computes it. */
        Vec3f position = desired()->position;
        actor->xzDistToPlayer = Math_Vec3f_DistXZ(&actor->world.pos, &position);
    }
}

static void finalize_player(PlayState* play, Player* p, const SaCheckpoint* s, CollisionPoly* floor,
                            float height, s32 floor_bg) {
    p->actor.world.pos = s->position;
    p->actor.prevPos = s->on_foot_movement ? s->previous_position : s->position;
    p->actor.home.pos = s->position;
    p->actor.home.rot = s->worldRotation;
    p->actor.world.rot = s->worldRotation;
    p->actor.shape.rot = s->shapeRotation;
    p->actor.room = s->room;
    p->actor.floorPoly = floor;
    p->actor.floorBgId = floor_bg;
    p->actor.floorHeight = height;
    p->actor.bgCheckFlags |= BGCHECKFLAG_GROUND;
    p->fallStartHeight = s->position.y;
    if (s->on_foot_movement) {
        func_8083A794(p, play);
        p->actor.velocity = s->velocity;
        p->actor.speed = s->actor_speed;
        p->linearVelocity = s->linear_velocity;
    } else {
        if (s->player_action == SA_PLAYER_TURN) {
            func_8083B0E4(play, p, s->yaw);
            // The initializer reads a shared per-update water scale. Shape and turn rate
            // here are the verified dry-ground Action 10 values from capture.
            p->unk_B4E = 1200;
        } else {
            func_80839E74(p, play);
        }
        p->actor.velocity.x = p->actor.velocity.y = p->actor.velocity.z = 0.0f;
        p->actor.speed = 0.0f;
        p->linearVelocity = 0.0f;
    }
    p->stateFlags1 &= ~PLAYER_STATE1_20000000;
    p->currentYaw = s->yaw;
}

static void reject(const char* stage) {
    recomp_printf("[Save Anywhere] op=%u snapshot=%08x%08x rejected=%s rollback=%d\n",
                  restore.operation, restore.snapshot[0], restore.snapshot[1], stage, restore.state.rolling_back);
    sa_restore_step(&restore.state, SA_RESTORE_REJECTED);
    if (restore.state.phase == SA_RESTORE_REQUIRED) {
        required(stage);
    } else {
        sa_progress("Checkpoint verification failed. Restoring the previous location…");
    }
}

RECOMP_CALLBACK("*", recomp_after_play_init)
void sa_after_init(PlayState* play) {
    if (!initializing(play)) {
        return;
    }
    const SaCheckpoint* s = desired();
    Player* p = GET_PLAYER(play);
    if (osGetTime() > restore.deadline || restore.unsafe_room || !p || p->actor.init || p->actor.update == NULL ||
        play->sceneId != s->scene || play->roomCtx.curRoom.num != s->room || play->roomCtx.status != 0 ||
        p->transformation != s->save.playerForm || play->csCtx.state != CS_STATE_IDLE || play->sramCtx.status != 0) {
        reject("scene, room, player or cutscene initialization");
        return;
    }
    // Tatl's companion init refreshes the hint and normally resets the timer on room entry.
    gSaveContext.save.saveInfo.playerData.tatlTimer = s->save.saveInfo.playerData.tatlTimer;
    // Player_Init repurposes the respawn records during spawn. Restore their persistent values.
    Lib_MemCpy(gSaveContext.respawn, (void*)s->respawn, sizeof(s->respawn));
    restore_save_mirror(s);
    play->transitionTrigger = TRANS_TRIGGER_OFF;
    play->transitionMode = TRANS_MODE_OFF;
    sa_restore_step(&restore.state, SA_RESTORE_INITIALIZED);
}

RECOMP_HOOK_RETURN("Play_Init")
void sa_play_init_return(void) {
    if (restore.state.phase == SA_RESTORE_TITLE) {
        if (restore.title_dispatch) {
            sa_restore_step(&restore.state, SA_RESTORE_TITLE_DISPATCHED);
            flash_guard.inhibited = 0;
        } else {
            sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
            required("title initialization");
        }
        return;
    }
    if (restore.state.phase == SA_RESTORE_WORLD || restore.state.phase == SA_RESTORE_INIT) {
        sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
        required("Play_Init returned before its completion callback");
    }
}

static unsigned first_difference(const u8* a, const u8* b, unsigned size) {
    unsigned offset = 0;
    while (offset < size && a[offset] == b[offset]) {
        ++offset;
    }
    return offset;
}

void sa_restore_frame(PlayState* play, u32 session) {
    if (backup_pending) {
        const SaStatus result = save_anywhere_storage(SA_POLL, NULL, backup_wire);
        if (result != SA_BUSY) {
            backup_pending = false;
        }
        if (restore.state.phase == SA_RESTORE_BACKUP) {
            if (restore.owner != play || session != restore.generation || !belongs_to_profile() ||
                osGetTime() >= restore.deadline || flash_guard.denied) {
                abort_backup("Load canceled. The original save could not be isolated for backup.");
            } else if (result != SA_BUSY) {
                const SaStatus status = result == SA_OK ? sa_get(backup_wire + SA_STATUS, 4) : result;
                if (status != SA_OK) {
                    if (recomp_get_config_u32("diagnostics")) {
                        recomp_printf("[Save Anywhere] native recovery op=%u failed status=%u\n", restore.operation, status);
                    }
                    abort_backup(status == SA_NATIVE_UNSETTLED ?
                                 "Load canceled. The original save on disk does not match the runtime." :
                                 status == SA_INCOMPATIBLE ?
                                 "Load canceled. The selected original save failed recovery validation." :
                                 "Load canceled. A verified native recovery backup could not be written.");
                } else {
                    if (recomp_get_config_u32("diagnostics")) {
                        recomp_printf("[Save Anywhere] native recovery op=%u slot=%u backup=%08x%08x\n",
                                      restore.operation, restore.identity[0], sa_get(backup_wire + SA_GENERATION, 4),
                                      sa_get(backup_wire + SA_GENERATION + 4, 4));
                    }
                    restore.state.phase = SA_RESTORE_IDLE;
                    sa_progress("Restoring checkpoint…");
                    start_transition(play);
                }
            }
            return;
        }
    }
    if (!sa_restore_active()) {
        return;
    }
    if (restore.state.phase == SA_RESTORE_REQUIRED) {
        return;
    }
    if (restore.owner != play || session != restore.generation || !belongs_to_profile()) {
        sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
        required("gameplay session or original save changed");
        return;
    }
    if (restore.state.phase == SA_RESTORE_ROLLBACK) {
        start_transition(play);
        return;
    }
    if (restore.state.phase != SA_RESTORE_VERIFY) {
        if (osGetTime() > restore.deadline) {
            sa_restore_step(&restore.state, SA_RESTORE_HANDOFF_LOST);
            required("scene handoff deadline");
        }
        return;
    }
    const SaCheckpoint* s = desired();
    Player* p = GET_PLAYER(play);
    if (osGetTime() >= restore.deadline) {
        reject("actor or scene initialization deadline");
        return;
    }
    const int world = sa_world_reconcile(play, &s->world);
    if (world == 0) {
        return;
    }
    if (world < 0 || !sa_world_verify(play, &s->world, false)) {
        reject("actor identity, behavior or collision");
        return;
    }
    u32 failed_participant;
    if (!sa_participants_restore(play, &s->participants, &failed_participant)) {
        recomp_printf("[Save Anywhere] participant %08x could not restore op=%u\n", failed_participant, restore.operation);
        reject("participating mod state");
        return;
    }
    CollisionPoly* floor;
    f32 height;
    s32 floor_bg;
    const DynaPolyActor* support = sa_world_floor(play, s);
    if (!p || (s->dynamic_floor && !support) ||
        !sa_find_floor(play, p, &s->position, support, &floor, &height, &floor_bg)) {
        reject("player floor or collision");
        return;
    }
    finalize_player(play, p, s, floor, height, floor_bg);
    if (!sa_participants_verify(play, &s->participants, SA_PARTICIPANT_AFTER_RESTORE, &failed_participant)) {
        recomp_printf("[Save Anywhere] participant %08x failed initial verification op=%u\n",
                      failed_participant, restore.operation);
        reject("participating mod state before simulation");
        return;
    }
    if (!sa_world_verify(play, &s->world, false)) {
        reject("actor state changed during participant restoration");
        return;
    }
    const SaPlayerAction action = desired_action(s);
    if (sa_player_action(p) != action || play->roomCtx.status != 0 || play->sramCtx.status != 0 ||
        play->transitionTrigger != TRANS_TRIGGER_OFF || play->csCtx.state != CS_STATE_IDLE) {
        reject("first playable frame collision or transition");
        return;
    }
    const unsigned attempt = restore.state.rolling_back;
    /* Fixed-time areas can round the render clock during their command processing.
     * The gameplay clock has already been seeded and remains subject to verification. */
    if (s->timeSpeed == 0) {
        gSaveContext.skyboxTime = s->skyboxTime;
    }
    if (s->environment_saved) {
        Rand_Seed(s->rng);
    }
    sa_capture(play, &restore.observed);
    if (s->player_action == SA_PLAYER_LEGACY) {
        restore.observed.player_action = SA_PLAYER_LEGACY;
    }
    // Actor records have already passed live world checks. Compare the remaining sections here.
    restore.observed.world = s->world;
    restore.observed.participants = s->participants;
    restore.observed.environment_saved = s->environment_saved;
    if (!sa_world_floor_capture(play, &restore.observed)) {
        reject("player support actor could not be verified");
        return;
    }
    const unsigned size = sa_checkpoint_codec(&restore.observed, restore.actual, sizeof(restore.actual), false);
    const unsigned offset = first_difference(restore.expected[attempt], restore.actual, size);
    const bool match = size && size == restore.size[attempt] && offset == size;
    if (recomp_get_config_u32("diagnostics") || !match) {
        recomp_printf("[Save Anywhere] restore scene=%d room=%d day=%d clock=%u form=%d exact_position=%d elapsed_us=%u\n",
                      play->sceneId, play->roomCtx.curRoom.num, gSaveContext.save.day, gSaveContext.save.time,
                      p->transformation, p->actor.world.pos.x == s->position.x && p->actor.world.pos.y == s->position.y &&
                      p->actor.world.pos.z == s->position.z, sa_elapsed_us(restore.started));
        recomp_printf("[Save Anywhere] first-frame expected=%08x actual=%08x day=%d clock=%u op=%u rollback=%u\n",
                      restore.digest[attempt], sa_payload_digest(restore.actual, size), gSaveContext.save.day,
                      gSaveContext.save.time, restore.operation, attempt);
    }
    if (!match) {
        recomp_printf("[Save Anywhere] mismatch op=%u offset=%u size=%u expected_size=%u expected=%02x actual=%02x\n",
                      restore.operation, offset, size, restore.size[attempt], offset < restore.size[attempt] ? restore.expected[attempt][offset] : 0,
                      offset < size ? restore.actual[offset] : 0);
        reject("gameplay fields");
        return;
    }
    restore.simulation_start = play->gameplayFrames;
    restore.stable_updates = 0;
    restore.actor_updates = 0;
    restore.time_updates = 0;
    restore.bottle_start = osGetTime();
    sa_restore_bottles(s);
    sa_restore_step(&restore.state, SA_RESTORE_SIMULATE);
}

RECOMP_CALLBACK("*", recomp_on_autosave)
void sa_trace_autosave(PlayState* play) {
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] native autosave scene=%d tick=%u restore_phase=%d\n",
                      play->sceneId, gSaveContext.save.time, restore.state.phase);
    }
}

RECOMP_HOOK("Actor_UpdateAll")
void sa_note_actor_update(PlayState* play, ActorContext* ctx) {
    if (sa_restore_simulating(play) && ctx == &play->actorCtx) {
        ++restore.actor_updates;
    }
}

RECOMP_HOOK("Environment_UpdateTime")
void sa_predict_clock_update(PlayState* play, EnvironmentContext* env, PauseContext* pause, MessageContext* message,
                             GameOverContext* game_over) {
    if (!sa_restore_simulating(play)) {
        return;
    }
    const SaCheckpoint* s = desired();
    ++restore.time_updates;
    const bool advances = !Environment_IsTimeStopped() && pause->state == PAUSE_STATE_OFF &&
                          game_over->state == GAMEOVER_INACTIVE && message->msgMode == MSGMODE_NONE &&
                          play->transitionMode == TRANS_MODE_OFF && play->transitionTrigger == TRANS_TRIGGER_OFF &&
                          CutsceneManager_GetCurrentCsId() == CS_ID_NONE && !Play_InCsMode(play);
    const u16 previous_skybox = gSaveContext.skyboxTime;
    restore.expected_tick = gSaveContext.save.time +
                            (advances && s->timeSpeed ? s->timeSpeed + s->save.timeSpeedOffset : 0);
    restore.expected_skybox = previous_skybox < CLOCK_TIME(6, 0) && restore.expected_tick >= CLOCK_TIME(6, 0) &&
                              restore.expected_tick < CLOCK_TIME(6, 0) + 0x10 ? previous_skybox : restore.expected_tick;
}

static const char* changed_progress(const SaCheckpoint* s) {
    const SaveInfo* expected = &s->save.saveInfo;
    const SaveInfo* live = &gSaveContext.save.saveInfo;
    const SavePlayerData* before = &expected->playerData;
    const SavePlayerData* after = &live->playerData;
    if (after->health != before->health || after->healthCapacity != before->healthCapacity ||
        after->magic != before->magic || after->magicLevel != before->magicLevel ||
        after->rupees != before->rupees || after->swordHealth != before->swordHealth ||
        gSaveContext.magicCapacity != s->magicCapacity) {
        return "health, magic or rupees after the first simulation";
    }
    const Inventory* a = &expected->inventory;
    const Inventory* b = &live->inventory;
    if (bcmp((void*)a->items, (void*)b->items, sizeof(a->items)) ||
        bcmp((void*)a->ammo, (void*)b->ammo, sizeof(a->ammo)) ||
        bcmp((void*)a->dungeonKeys, (void*)b->dungeonKeys, sizeof(a->dungeonKeys)) ||
        bcmp((void*)a->dungeonItems, (void*)b->dungeonItems, sizeof(a->dungeonItems)) ||
        bcmp((void*)a->strayFairies, (void*)b->strayFairies, sizeof(a->strayFairies)) ||
        a->upgrades != b->upgrades || a->questItems != b->questItems) {
        return "inventory or dungeon progress after the first simulation";
    }
    if (expected->equips.equipment != live->equips.equipment ||
        gSaveContext.save.equippedMask != s->save.equippedMask ||
        bcmp((void*)expected->equips.buttonItems, (void*)live->equips.buttonItems, sizeof(live->equips.buttonItems)) ||
        bcmp((void*)expected->equips.cButtonSlots, (void*)live->equips.cButtonSlots, sizeof(live->equips.cButtonSlots))) {
        return "equipment after the first simulation";
    }
    if (bcmp((void*)expected->weekEventReg, (void*)live->weekEventReg, sizeof(live->weekEventReg))) {
        return "quest events after the first simulation";
    }
    return NULL;
}

void sa_restore_after_update(PlayState* play) {
    if (!sa_restore_simulating(play)) {
        return;
    }
    const SaCheckpoint* s = desired();
    u32 failed_participant;
    if (!restore.stable_updates &&
        !sa_participants_verify(play, &s->participants, SA_PARTICIPANT_AFTER_SIMULATION, &failed_participant)) {
        recomp_printf("[Save Anywhere] participant %08x failed first update verification op=%u\n",
                      failed_participant, restore.operation);
        reject("participating mod state after the first simulation");
        return;
    }
    const Player* p = GET_PLAYER(play);
    const bool night = restore.expected_tick < CLOCK_TIME(6, 0) || restore.expected_tick >= CLOCK_TIME(18, 0);
    if (flash_guard.denied || restore.actor_updates != 1 || restore.time_updates != 1 ||
        play->gameplayFrames != restore.simulation_start + 1 || !play->state.running ||
        play->sceneId != s->scene || play->roomCtx.curRoom.num != s->room || play->roomCtx.status != 0 ||
        gSaveContext.save.entrance != s->save.entrance || gSaveContext.respawnFlag != 0 ||
        gSaveContext.sceneLayer != 0 ||
        play->transitionMode != TRANS_MODE_OFF || play->transitionTrigger != TRANS_TRIGGER_OFF ||
        play->sramCtx.status != 0 || play->csCtx.state != CS_STATE_IDLE ||
        gSaveContext.save.day != s->save.day || gSaveContext.save.eventDayCount != s->save.eventDayCount ||
        gSaveContext.save.time != restore.expected_tick || gSaveContext.skyboxTime != restore.expected_skybox ||
        gSaveContext.save.isNight != night || gSaveContext.save.timeSpeedOffset != s->save.timeSpeedOffset ||
        R_TIME_SPEED != s->timeSpeed) {
        if (recomp_get_config_u32("diagnostics")) {
            recomp_printf("[Save Anywhere] stabilization op=%u frame=%u actors=%u time_updates=%u tick=%u expected=%u halt=%d write_blocked=%d\n",
                          restore.operation, play->gameplayFrames, restore.actor_updates, restore.time_updates,
                          gSaveContext.save.time, restore.expected_tick, play->haltAllActors, flash_guard.denied);
        }
        reject("first simulation world, transition or clock");
        return;
    }
    const SaPlayerAction action = p ? sa_player_action(p) : SA_PLAYER_LEGACY;
    const DynaPolyActor* support = sa_world_floor(play, s);
    if (!p || p->transformation != s->save.playerForm || !p->actor.floorPoly ||
        (s->dynamic_floor && !support) || p->actor.floorBgId != (support ? support->bgId : BGCHECK_SCENE) ||
        !(p->actor.bgCheckFlags & BGCHECKFLAG_GROUND) ||
        (action != desired_action(s) && action != SA_PLAYER_STAND) ||
        (!restore.stable_updates &&
         (!(fabsf(p->actor.world.pos.x - s->position.x) <= (s->on_foot_movement ? 20.0f : 1.0f)) ||
          !(fabsf(p->actor.world.pos.z - s->position.z) <= (s->on_foot_movement ? 20.0f : 1.0f)) ||
          !(fabsf(p->actor.world.pos.y - s->position.y) <= (s->on_foot_movement ? 12.0f : 2.0f))))) {
        reject("first simulation player or collision");
        return;
    }
    if (!sa_world_verify(play, &s->world, true)) {
        reject("actor behavior after the first simulation");
        return;
    }
    if (!sa_world_flags_verify(play, &s->world, &s->flags)) {
        reject("scene flags after the first simulation");
        return;
    }
    const char* progress = changed_progress(s);
    if (progress) {
        reject(progress);
        return;
    }
    const unsigned elapsed_centiseconds = sa_elapsed_us(restore.bottle_start) / 10000 + 1;
    for (unsigned i = 0; i < BOTTLE_MAX; ++i) {
        const unsigned saved = s->bottle_centiseconds[i];
        const OSTime remaining = gSaveContext.bottleTimerCurTimes[i];
        if (saved ? (gSaveContext.bottleTimerStates[i] != BOTTLE_TIMER_STATE_COUNTING ||
                     gSaveContext.bottleTimerTimeLimits[i] != saved || remaining > saved ||
                     saved - remaining > elapsed_centiseconds) :
                    gSaveContext.bottleTimerStates[i] != BOTTLE_TIMER_STATE_OFF) {
            reject("timed bottle contents");
            return;
        }
    }
    if (!restore.stable_updates && recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] first simulated update op=%u frame=%u tick_before=%u tick_after=%u movement=%u elapsed_us=%u\n",
                      restore.operation, play->gameplayFrames - restore.simulation_start, s->save.time,
                      gSaveContext.save.time, s->on_foot_movement, sa_elapsed_us(restore.started));
    }
    if (flash_guard.denied) {
        reject("native save requested during verification");
        return;
    }
    if (++restore.stable_updates < 3) {
        restore.simulation_start = play->gameplayFrames;
        restore.actor_updates = restore.time_updates = 0;
        return;
    }
    const bool rollback = restore.state.rolling_back;
    if (!rollback) {
        // Start a normal autosave interval for the loaded gameplay timeline.
        recomp_reset_autosave_timer();
    }
    sa_restore_step(&restore.state, SA_RESTORE_VERIFIED);
    flash_guard.inhibited = 0;
    if (recomp_get_config_u32("diagnostics")) {
        recomp_printf("[Save Anywhere] restore completed op=%u scene=%d room=%d position_mm=%d,%d,%d tick=%u frames=%u rollback=%d saved_tick=%u\n",
                      restore.operation, play->sceneId, play->roomCtx.curRoom.num,
                      (s32)(p->actor.world.pos.x * 1000), (s32)(p->actor.world.pos.y * 1000),
                      (s32)(p->actor.world.pos.z * 1000), gSaveContext.save.time, restore.stable_updates, rollback, s->save.time);
    }
    sa_report(rollback ? "Load failed. Previous position and progress restored and verified in play." :
                        "Checkpoint restored. Position, progress and clock verified in play.", rollback);
}

void sa_restore_protect_autosave(PlayState* play) {
    if ((sa_restore_active() || sa_ui_visible()) && !restore.hud_owner) {
        // The stable autosave predicate requires HUD_VISIBILITY_ALL. This runs immediately
        // before that check and is undone before drawing or destroying the PlayState.
        restore.saved_hud = gSaveContext.hudVisibility;
        restore.hud_owner = play;
        gSaveContext.hudVisibility = HUD_VISIBILITY_IDLE;
    }
}

/* The ordinary countdowns update in the HUD draw path, outside FrameAdvance. */
RECOMP_HOOK("Interface_DrawTimers")
void sa_hold_draw_timers(PlayState* play) {
    if (sa_restore_active() || sa_ui_visible()) {
        restore.saved_timer_pause = play->pauseCtx.state;
        restore.draw_timer_pause = &play->pauseCtx;
        play->pauseCtx.state = PAUSE_STATE_OPENING_0;
    }
}

RECOMP_HOOK_RETURN("Interface_DrawTimers")
void sa_release_draw_timers(void) {
    if (restore.draw_timer_pause) {
        restore.draw_timer_pause->state = restore.saved_timer_pause;
        restore.draw_timer_pause = NULL;
    }
}

RECOMP_HOOK("Play_Draw")
void sa_after_autosave_check(PlayState* play) {
    release_autosave_guard(&play->state);
}

/* FrameAdvance skips the main simulation, while Environment_Update still runs outside its guard. */
RECOMP_HOOK("Environment_Update")
void sa_hold_environment(PlayState* play, EnvironmentContext* env, LightContext* light, PauseContext* pause) {
    if ((sa_restore_active() && !sa_restore_simulating(play)) || sa_ui_visible()) {
        restore.saved_pause = pause->state;
        restore.environment_pause = pause;
        pause->state = PAUSE_STATE_OPENING_0;
    }
}

RECOMP_HOOK_RETURN("Environment_Update")
void sa_release_environment(void) {
    if (restore.environment_pause) {
        restore.environment_pause->state = restore.saved_pause;
        restore.environment_pause = NULL;
    }
}
