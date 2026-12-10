// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_ABI_GUEST_H
#define SA_ABI_GUEST_H

/* Private Save Anywhere views of live US rev 1 data and callable game symbols. */

#include "constants.h"
#include "play.h"
#include "save.h"

void Actor_SetObjectDependency(PlayState*, Actor*);
s16 Actor_WorldYawTowardActor(Actor*, Actor*);
s32 BgCheck_EntityCheckCeiling(CollisionContext*, f32*, Vec3f*, f32, CollisionPoly **, s32*, Actor*);
s32 BgCheck_EntityLineTest2(CollisionContext*, Vec3f*, Vec3f*, Vec3f*, CollisionPoly **, s32, s32, s32, s32, s32*, Actor*);
f32 BgCheck_EntityRaycastFloor5(CollisionContext*, CollisionPoly **, s32*, Actor*, Vec3f*);
s32 BgCheck_EntitySphVsWall4(CollisionContext*, Vec3f*, Vec3f*, Vec3f*, f32, CollisionPoly **, s32*, Actor*, f32);
s16 CutsceneManager_GetCurrentCsId(void);
DynaPolyActor* DynaPoly_GetActor(CollisionContext*, s32);
void DynaPoly_UpdateContext(PlayState*, DynaCollisionContext*);
s32 Entrance_GetSceneIdAbsolute(u16);
s32 Entrance_GetSpawnNum(u16);
u8 Environment_IsTimeStopped(void);
s32 Flags_GetClear(PlayState*, s32);
s32 Flags_GetClearTemp(PlayState*, s32);
s32 Flags_GetCollectible(PlayState*, s32);
s32 Flags_GetSwitch(PlayState*, s32);
s32 Flags_GetTreasure(PlayState*, s32);
void* Lib_MemCpy(void*, void*, size_t);
f32 Math_CosF(f32);
f32 Math_CosS(s16);
f32 Math_SinF(f32);
f32 Math_SinS(s16);
f32 Math_Vec3f_DistXZ(Vec3f*, Vec3f*);
s32 Object_IsLoaded(ObjectContext*, s32);
void Object_UpdateEntries(ObjectContext*);
s16 Play_GetOriginalSceneId(s16);
bool Play_InCsMode(PlayState*);
u32 Rand_Next(void);
void Rand_Seed(u32);
s32 WaterBox_GetSurface1(PlayState*, CollisionContext*, f32, f32, f32*, WaterBox **);
int bcmp(void*, void*, int);
void bzero(void*, int);
extern u16 gEquipMasks[];
extern u8 gEquipShifts[];
extern u8 gItemSlots[];
extern RegEditor* gRegEditor;
extern SaveContext gSaveContext;
extern uintptr_t gSegments[16];
extern u16 gUpgradeCapacities[][4];
extern u32 gUpgradeMasks[8];
extern u8 gUpgradeShifts[8];
extern u8 gWeatherMode;
OSTime osGetTime(void);
s32 osSendMesg(OSMesgQueue*, OSMesg, s32);
int sprintf(char*, const char*, ...);

/* Operations on the guest values above. These resolve to local arithmetic or field access. */
#define ARRAY_COUNT(array) ((s32)(sizeof(array) / sizeof(*(array))))
#define CONTROLLER1(state) ((state)->input)
#define GET_PLAYER(play) ((Player*)((play)->actorCtx.actorLists[ACTORCAT_PLAYER].first))
#define R_TIME_SPEED (gRegEditor->data[15])
#define SLOT(item) (gItemSlots[(item)])
#define MAX(left, right) ((left) < (right) ? (right) : (left))
#define MIN(left, right) ((left) < (right) ? (left) : (right))
#define fabsf(value) __builtin_fabsf((f32)(value))

/* Game days partition 65536 ticks into 1440 minutes. */
#define CLOCK_TIME(hour, minute) ((s32)((60 * (hour) + (minute)) * 65536 / 1440))
#define SECONDS_TO_TIMER(seconds) (100 * (seconds))
#define OS_USEC_TO_CYCLES(microseconds) ((u64)(microseconds) * 3000 / 64)
#define OS_SEC_TO_CYCLES(seconds) OS_USEC_TO_CYCLES((seconds) * 1000000)

#define ENTRANCE(scene, spawn) ((ENTR_SCENE_##scene & 127) * 512 + ((spawn) & 31) * 16)
#define PLAYER_PARAMS(camera, mode) (((camera) & 255) + (((mode) & 15) * 256))

static inline int CHECK_EVENTINF(unsigned code) {
    return gSaveContext.eventInf[code / 16] & (1 << (code % 16));
}

static inline unsigned DOOR_GET_TRANSITION_ID(const Actor* actor) {
    return (u16)actor->params / 1024;
}

static inline int ENBOX_GET_CHEST_FLAG(const Actor* actor) {
    return actor->params & 31;
}

static inline int ENDOOR_GET_TYPE(const Actor* actor) {
    return ((u16)actor->params / 128) & 7;
}

/* Parameter fields have the same packing in placements and live actors. */
#define OBJ_SWITCH_GET_TYPE(value) ((value)->params & 7)
#define OBJ_SWITCH_GET_SUBTYPE(value) (((u16)(value)->params / 16) & 7)
#define OBJ_SWITCH_GET_SWITCH_FLAG(value) (((u16)(value)->params / 256) & 127)
#define OBJ_SWITCH_IS_FROZEN(value) (((value)->params & 128) != 0)

#include "checks.h"

#endif
