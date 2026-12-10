// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_ABI_PLAY_H
#define SA_ABI_PLAY_H

/* Scene, room and gameplay context views used by the guest hooks. */

#include "actors.h"

typedef union SceneCmd SceneCmd;
typedef struct SaTransitionSide {
    s8 room;
    u8 reserved_1;
} SaTransitionSide;

typedef struct Room {
    _Alignas(4) s8 num;
    u8 reserved_1[0x13];
} Room;

typedef struct RoomContext {
    Room curRoom;
    Room prevRoom;
    u8 reserved_28[0x9];
    s8 status;
    u8 reserved_32[0x4e];
} RoomContext;

typedef struct TransitionActorEntry {
    SaTransitionSide sides[2];
    s16 id;
    Vec3s pos;
    s16 rotY;
    u16 params;
} TransitionActorEntry;

typedef struct DoorContext {
    u8 numTransitionActors;
    TransitionActorEntry* transitionActorList;
} DoorContext;

typedef struct ObjectContext {
    _Alignas(4) u8 reserved_0[0x958];
} ObjectContext;

typedef struct CutsceneContext {
    _Alignas(4) u8 reserved_0[0x8];
    u8 state;
    u8 reserved_9[0x4b];
} CutsceneContext;

typedef struct LightContext {
    _Alignas(4) u8 reserved_0[0x10];
} LightContext;

typedef struct Camera {
    _Alignas(4) u8 reserved_0[0x140];
    s16 status;
    u8 reserved_142[0x36];
} Camera;

typedef struct GameState {
    _Alignas(4) u8 reserved_0[0x14];
    Input input[4];
    u8 reserved_74[0x27];
    u8 running;
    u8 reserved_9c[0x8];
} GameState;

typedef struct FrameAdvanceContext {
    s32 enabled;
    u8 reserved_4[0x4];
} FrameAdvanceContext;

typedef struct SramContext {
    _Alignas(8) u8 reserved_0[0xc];
    s16 status;
    u8 reserved_e[0x1a];
} SramContext;

typedef struct MessageContext {
    _Alignas(8) u8 reserved_0[0x11f22];
    u8 msgMode;
    u8 reserved_11f23[0x1bd];
} MessageContext;

typedef struct PauseContext {
    _Alignas(8) u8 reserved_0[0x1ec];
    u16 state;
    u8 reserved_1ee[0xe2];
} PauseContext;

typedef struct GameOverContext {
    u16 state;
} GameOverContext;

typedef struct EnvironmentContext {
    _Alignas(4) u8 reserved_0[0x2];
    u16 sceneTimeSpeed;
    u8 reserved_4[0xfc];
} EnvironmentContext;

typedef struct RegEditor {
    _Alignas(4) u8 reserved_0[0x14];
    s16 data[2784];
} RegEditor;

typedef struct PlayState {
    GameState state;
    s16 sceneId;
    u8 reserved_a6[0x75a];
    Camera* cameraPtrs[4];
    u8 reserved_810[0x18];
    FrameAdvanceContext frameAdvCtx;
    CollisionContext colCtx;
    ActorContext actorCtx;
    CutsceneContext csCtx;
    u8 reserved_1f78[0x2740];
    SramContext sramCtx;
    u8 reserved_46e0[0x228];
    MessageContext msgCtx;
    u8 reserved_169e8[0x348];
    PauseContext pauseCtx;
    GameOverContext gameOverCtx;
    EnvironmentContext envCtx;
    u8 reserved_17104[0xc84];
    ObjectContext objectCtx;
    RoomContext roomCtx;
    DoorContext doorCtx;
    u8 reserved_18768[0xd8];
    u32 gameplayFrames;
    u8 reserved_18844[0x1];
    u8 haltAllActors;
    s16 numSetupActors;
    u8 numRooms;
    u8 reserved_18849[0x7];
    ActorEntry* linkActorEntry;
    ActorEntry* setupActorList;
    u8 reserved_18858[0x1d];
    s8 transitionTrigger;
    u8 reserved_18876[0x4];
    u16 nextEntrance;
    u8 reserved_1887c[0x8];
    CollisionCheckContext colChkCtx;
    u8 reserved_18b20[0x28];
    u8 curSpawn;
    u8 reserved_18b49[0x1];
    u8 transitionMode;
    u8 reserved_18b4b[0x70d];
} PlayState;

#endif
