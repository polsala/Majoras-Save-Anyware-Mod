// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_ABI_SAVE_H
#define SA_ABI_SAVE_H

/* Save and clock state used by the checkpoint codec and restore path. */

#include "types.h"

typedef struct HorseData {
    s16 sceneId;
    Vec3s pos;
    s16 yaw;
} HorseData;

typedef struct ItemEquips {
    u8 buttonItems[4][4];
    u8 cButtonSlots[4][4];
    u16 equipment;
} ItemEquips;

typedef struct Inventory {
    u8 items[48];
    s8 ammo[24];
    u32 upgrades;
    u32 questItems;
    u8 dungeonItems[10];
    s8 dungeonKeys[9];
    s8 defenseHearts;
    s8 strayFairies[10];
    char dekuPlaygroundPlayerName[3][8];
} Inventory;

typedef struct PermanentSceneFlags {
    u32 chest;
    u32 switch0;
    u32 switch1;
    u32 clearedRoom;
    u32 collectible;
    u32 unk_14;
    u32 rooms;
} PermanentSceneFlags;

typedef struct CycleSceneFlags {
    u32 chest;
    u32 switch0;
    u32 switch1;
    u32 clearedRoom;
    u32 collectible;
} CycleSceneFlags;

typedef struct RespawnData {
    Vec3f pos;
    s16 yaw;
    s16 playerParams;
    u16 entrance;
    u8 roomIndex;
    s8 data;
    u32 tempSwitchFlags;
    u32 unk_18;
    u32 tempCollectFlags;
} RespawnData;

typedef struct SavePlayerData {
    char newf[6];
    u16 threeDayResetCount;
    char playerName[8];
    s16 healthCapacity;
    s16 health;
    s8 magicLevel;
    s8 magic;
    s16 rupees;
    u16 swordHealth;
    u16 tatlTimer;
    u8 isMagicAcquired;
    u8 isDoubleMagicAcquired;
    u8 doubleDefense;
    u8 unk_1F;
    u8 owlWarpId;
    u16 owlActivationFlags;
    u8 unk_24;
    s16 savedSceneId;
} SavePlayerData;

typedef struct SaveInfo {
    SavePlayerData playerData;
    ItemEquips equips;
    Inventory inventory;
    PermanentSceneFlags permanentSceneFlags[120];
    u8 reserved_df4[0x54];
    u32 dekuPlaygroundHighScores[3];
    u32 pictoFlags0;
    u32 pictoFlags1;
    u8 reserved_e5c[0x8];
    u32 unk_E64[7];
    u32 scenesVisible[7];
    u32 skullTokenCount;
    u32 unk_EA0;
    u8 reserved_ea4[0x4];
    u32 unk_EA8[2];
    u32 stolenItems;
    u8 reserved_eb4[0x4];
    u32 highScores[7];
    u8 weekEventReg[100];
    u32 regionsVisited;
    u32 worldMapCloudVisibility;
    u8 unk_F40;
    u8 scarecrowSpawnSongSet;
    u8 scarecrowSpawnSong[128];
    s8 bombersCaughtNum;
    s8 bombersCaughtOrder[5];
    s8 lotteryCodes[3][3];
    s8 spiderHouseMaskOrder[6];
    s8 bomberCode[5];
    HorseData horseData;
} SaveInfo;

typedef struct Save {
    s32 entrance;
    u8 equippedMask;
    u8 isFirstCycle;
    u8 unk_06;
    u8 linkAge;
    s32 cutsceneIndex;
    u16 time;
    u16 owlWarpId;
    s32 isNight;
    s32 timeSpeedOffset;
    s32 day;
    s32 eventDayCount;
    u8 playerForm;
    u8 snowheadCleared;
    u8 hasTatl;
    u8 isOwlSave;
    SaveInfo saveInfo;
} Save;

typedef struct SaveContext {
    Save save;
    u8 eventInf[8];
    u8 unk_1014;
    u16 jinxTimer;
    s16 rupeeAccumulator;
    u8 bottleTimerStates[6];
    OSTime bottleTimerStartOsTimes[6];
    u64 bottleTimerTimeLimits[6];
    u64 bottleTimerCurTimes[6];
    OSTime bottleTimerPausedOsTimes[6];
    u8 pictoPhotoI5[11200];
    s32 fileNum;
    s16 powderKegTimer;
    s32 gameMode;
    s32 sceneLayer;
    s32 respawnFlag;
    RespawnData respawn[8];
    f32 entranceSpeed;
    u16 entranceSound;
    u8 reserved_3dba[0x1];
    u8 retainWeatherMode;
    s16 dogParams;
    u8 envHazardTextTriggerFlags;
    u8 showTitleCard;
    u8 reserved_3dc0[0x10];
    u8 timerStates[7];
    u8 reserved_3dd7[0x14b];
    u16 hudVisibility;
    u8 reserved_3f24[0x4];
    s16 magicState;
    u8 reserved_3f2a[0x4];
    s16 magicCapacity;
    u8 reserved_3f30[0x8];
    u16 minigameStatus;
    u8 reserved_3f3a[0x10];
    u16 nextCutsceneIndex;
    u8 cutsceneTrigger;
    u16 nextDayTime;
    u8 reserved_3f50[0x2];
    u16 skyboxTime;
    u8 dogIsLost;
    u8 nextTransitionType;
    u8 reserved_3f56[0x2];
    s16 sunsSongState;
    s16 healthAccumulator;
    u8 reserved_3f5c[0x4];
    u8 screenScaleFlag;
    u8 reserved_3f61[0x7];
    CycleSceneFlags cycleSceneFlags[120];
    u8 reserved_48c8[0x2];
    u8 masksGivenOnMoon[27];
} SaveContext;

#endif
