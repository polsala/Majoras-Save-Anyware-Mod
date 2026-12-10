// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_ABI_ACTORS_H
#define SA_ABI_ACTORS_H

/* Actor, player and collision views used for placement and restore verification. */

#include "types.h"

typedef struct Actor Actor;
typedef struct PlayState PlayState;
typedef struct Player Player;
typedef struct EnItem00 EnItem00;
typedef struct EnBox EnBox;
typedef struct EnDoor EnDoor;
typedef struct DoorShutter DoorShutter;
typedef struct ObjOshihiki ObjOshihiki;
typedef struct ObjSwitch ObjSwitch;
typedef struct BgF40Flift BgF40Flift;
typedef struct CollisionPoly CollisionPoly;
typedef struct WaterBox WaterBox;

typedef void (*ActorFunc)(Actor*, PlayState*);
typedef void (*PlayerActionFunc)(Player*, PlayState*);
typedef void (*EnItem00ActionFunc)(EnItem00*, PlayState*);
typedef void (*EnBoxActionFunc)(EnBox*, PlayState*);
typedef void (*EnDoorActionFunc)(EnDoor*, PlayState*);
typedef void (*DoorShutterActionFunc)(DoorShutter*, PlayState*);
typedef void (*ObjOshihikiActionFunc)(ObjOshihiki*, PlayState*);
typedef void (*ObjSwitchActionFunc)(ObjSwitch*, PlayState*);
typedef void (*ObjSwitchSetupActionFunc)(ObjSwitch*);
typedef void (*BgF40FliftActionFunc)(BgF40Flift*, PlayState*);

typedef struct SaPlayerActionVar {
    s16 actionVar2;
} SaPlayerActionVar;

typedef struct ActorShape {
    _Alignas(4) Vec3s rot;
    u8 reserved_6[0x2a];
} ActorShape;

typedef struct Actor {
    s16 id;
    u8 category;
    s8 room;
    u8 reserved_4[0x4];
    PosRot home;
    s16 params;
    s8 objectSlot;
    u8 reserved_1f[0x5];
    PosRot world;
    u8 reserved_38[0x20];
    Vec3f scale;
    Vec3f velocity;
    f32 speed;
    f32 gravity;
    u8 reserved_78[0x8];
    CollisionPoly* floorPoly;
    u8 reserved_84[0x1];
    u8 floorBgId;
    f32 floorHeight;
    u8 reserved_8c[0x4];
    u16 bgCheckFlags;
    s16 yawTowardsPlayer;
    u8 reserved_94[0x4];
    f32 xzDistToPlayer;
    u8 reserved_9c[0x20];
    ActorShape shape;
    u8 reserved_ec[0x1c];
    Vec3f prevPos;
    u8 reserved_114[0xc];
    Actor* parent;
    Actor* child;
    u8 reserved_128[0x4];
    Actor* next;
    ActorFunc init;
    u8 reserved_134[0x4];
    ActorFunc update;
    u8 reserved_13c[0x8];
} Actor;

typedef struct DynaPolyActor {
    Actor actor;
    s32 bgId;
    f32 pushForce;
    u8 reserved_14c[0x4];
    s16 yRotation;
    u8 reserved_152[0xa];
} DynaPolyActor;

typedef struct Collider {
    Actor* actor;
    u8 reserved_4[0xd];
    u8 acFlags;
    u8 ocFlags1;
    u8 reserved_13[0x1];
    u8 colType;
    u8 shape;
} Collider;

typedef struct ColliderJntSph {
    Collider base;
    s32 count;
    u8 reserved_1c[0x4];
} ColliderJntSph;

typedef struct ColliderTris {
    Collider base;
    s32 count;
    u8 reserved_1c[0x4];
} ColliderTris;

typedef struct CollisionCheckContext {
    u8 reserved_0[0xcc];
    s32 colACCount;
    Collider* colAC[60];
    s32 colOCCount;
    Collider* colOC[50];
    u8 reserved_28c[0x10];
} CollisionCheckContext;

typedef struct DynaCollisionContext {
    _Alignas(4) u8 reserved_0[0x138c];
    u16 bgActorFlags[50];
    u8 reserved_13f0[0x28];
} DynaCollisionContext;

typedef struct CollisionContext {
    u8 reserved_0[0x50];
    DynaCollisionContext dyna;
    u8 reserved_1468[0x8];
} CollisionContext;

typedef struct ActorContextSceneFlags {
    u32 switches[4];
    u32 chest;
    u32 clearedRoom;
    u32 clearedRoomTemp;
    u32 collectible[4];
} ActorContextSceneFlags;

typedef struct ActorListEntry {
    u8 reserved_0[0x4];
    Actor* first;
    u8 reserved_8[0x4];
} ActorListEntry;

typedef struct ActorContext {
    u8 reserved_0[0xc];
    s16 halfDaysBit;
    ActorListEntry actorLists[12];
    u8 reserved_a0[0x118];
    ActorContextSceneFlags sceneFlags;
    u8 reserved_1e4[0x84];
    u8 isOverrideInputOn;
    u8 reserved_269[0x1b];
} ActorContext;

typedef struct ActorEntry {
    s16 id;
    Vec3s pos;
    Vec3s rot;
    s16 params;
} ActorEntry;

typedef struct Color_RGB8 {
    u8 r;
    u8 g;
    u8 b;
} Color_RGB8;

typedef struct SkelAnime {
    u8 reserved_0[0x10];
    f32 endFrame;
    u8 reserved_14[0x4];
    f32 curFrame;
    u8 reserved_1c[0x28];
} SkelAnime;

typedef struct EnItem00 {
    u8 reserved_0[0x144];
    EnItem00ActionFunc actionFunc;
    s16 collectibleFlag;
    u8 reserved_14a[0x8];
    s16 unk152;
    u8 reserved_154[0x54];
} EnItem00;

typedef struct EnBox {
    DynaPolyActor dyna;
    SkelAnime skelAnime;
    u8 reserved_1a0[0xc];
    EnBoxActionFunc actionFunc;
    u8 reserved_1b0[0x3c];
    s16 unk_1EC;
    u8 reserved_1ee[0x1];
    u8 alpha;
    u8 reserved_1f0[0x1];
    u8 type;
    u8 iceSmokeTimer;
    u8 reserved_1f3[0x29];
    s32 getItemId;
    u8 reserved_220[0x4];
} EnBox;

typedef struct KnobDoorActor {
    DynaPolyActor dyna;
    u8 reserved_15c[0x45];
    u8 playOpenAnim;
} KnobDoorActor;

typedef struct SlidingDoorActor {
    _Alignas(4) u8 reserved_0[0x15c];
    s16 unk_15C;
} SlidingDoorActor;

typedef struct EnDoor {
    KnobDoorActor knobDoor;
    u8 doorType;
    u8 switchFlag;
    u8 unk_1A6;
    s8 openTimer;
    u8 reserved_1a8[0x20];
    EnDoorActionFunc actionFunc;
} EnDoor;

typedef struct DoorShutter {
    SlidingDoorActor slidingDoor;
    u8 reserved_160[0x3];
    u8 unk_163;
    u8 reserved_164[0x1];
    s8 objectSlot;
    s8 unk_166;
    u8 reserved_167[0x5];
    DoorShutterActionFunc actionFunc;
} DoorShutter;

typedef struct ObjOshihiki {
    DynaPolyActor dyna;
    ObjOshihikiActionFunc actionFunc;
    u16 stateFlags;
    s16 timer;
    f32 yawSin;
    f32 yawCos;
    u8 reserved_16c[0xc];
    s32 floorBgIds[5];
    CollisionPoly* floorPolys[5];
    u8 reserved_1a0[0x14];
    s16 highestFloor;
    u8 cantMove;
    ObjOshihiki* blockUnder;
    u8 reserved_1bc[0x10];
} ObjOshihiki;

typedef struct ObjSwitch {
    DynaPolyActor dyna;
    ObjSwitchActionFunc actionFunc;
    s16 floorSwitchReleaseTimer;
    s16 disableCrystalSwitchTimer;
    s8 eyeTexIndex;
    u8 reserved_165[0x7];
    Color_RGB8 color;
    u8 collisionFlags;
    s8 floorSwitchPlayerSnapState;
    s8 nextSwitchFlagState;
    s8 isPlayingCutscene;
    ObjSwitchSetupActionFunc setupFunc;
    union {
        ColliderJntSph colliderJntSph;
        ColliderTris colliderTris;
    };
    u8 reserved_198[0xc0];
} ObjSwitch;

typedef struct BgF40Flift {
    DynaPolyActor dyna;
    BgF40FliftActionFunc actionFunc;
    s32 timer;
} BgF40Flift;

typedef struct PlayerAgeProperties {
    f32 ceilingCheckHeight;
    u8 reserved_4[0x34];
    f32 wallCheckRadius;
    u8 reserved_3c[0xa0];
} PlayerAgeProperties;

typedef struct Player {
    Actor actor;
    u8 reserved_144[0x7];
    u8 transformation;
    u8 reserved_14c[0x200];
    Actor* heldActor;
    u8 reserved_350[0x40];
    Actor* rideActor;
    u8 reserved_394[0x39c];
    Actor* lockOnActor;
    u8 reserved_734[0x14];
    PlayerActionFunc actionFunc;
    u8 reserved_74c[0x31c];
    PlayerAgeProperties* ageProperties;
    u32 stateFlags1;
    u8 reserved_a70[0x35];
    u8 unk_AA5;
    u8 reserved_aa6[0x2a];
    f32 linearVelocity;
    s16 currentYaw;
    u8 reserved_ad6[0x5];
    s8 meleeWeaponState;
    u8 reserved_adc[0xc];
    SaPlayerActionVar av2;
    u8 reserved_aea[0x64];
    s16 unk_B4E;
    u8 reserved_b50[0x15];
    u8 shockTimer;
    u8 reserved_b66[0x2];
    s16 fallStartHeight;
    u8 reserved_b6a[0x1da];
    u8 isBurning;
    u8 reserved_d45[0x17];
    s8 invincibilityTimer;
    u8 reserved_d5d[0x1b];
} Player;

#endif
