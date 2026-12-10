// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_ABI_TYPES_H
#define SA_ABI_TYPES_H

/* Primitive and controller types for the big-endian o32 guest. */

#if !defined(__mips__) || !defined(_ABIO32) || _MIPS_SIM != _ABIO32 || !defined(__MIPSEB__)
#error Save Anywhere requires the big-endian MIPS o32 ABI
#endif

typedef signed char s8;
typedef unsigned char u8;
typedef signed short s16;
typedef unsigned short u16;
typedef signed long s32;
typedef unsigned long u32;
typedef signed long long s64;
typedef unsigned long long u64;
typedef float f32;
typedef unsigned long uintptr_t;
typedef __SIZE_TYPE__ size_t;

typedef _Bool bool;
#define true 1
#define false 0
#define NULL ((void*)0)

typedef u64 OSTime;
typedef void* OSMesg;

typedef struct Vec3s {
    s16 x;
    s16 y;
    s16 z;
} Vec3s;

typedef struct Vec3f {
    f32 x;
    f32 y;
    f32 z;
} Vec3f;

typedef struct PosRot {
    Vec3f pos;
    Vec3s rot;
} PosRot;

typedef struct OSContPad {
    u16 button;
    u8 reserved_2[0x4];
} OSContPad;

typedef struct Input {
    OSContPad cur;
    u8 reserved_6[0x6];
    OSContPad press;
    OSContPad rel;
} Input;

typedef struct OSMesgQueue {
    _Alignas(4) u8 reserved_0[0x18];
} OSMesgQueue;

typedef struct FlashromRequest {
    s32 requestType;
    s32 response;
    u8 reserved_8[0xc];
    OSMesgQueue messageQueue;
} FlashromRequest;

#endif
