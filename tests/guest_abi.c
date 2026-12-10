// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "global.h"
#include "regs.h"
#include "sys_flashrom.h"
#include "libc64/sprintf.h"
#include "libc64/qrand.h"
#include "overlays/kaleido_scope/ovl_kaleido_scope/z_kaleido_scope.h"
#include "overlays/actors/ovl_En_Box/z_en_box.h"
enum { DOOR_LIMB_MAX = 5 };
#include "overlays/actors/ovl_En_Door/z_en_door.h"
#include "overlays/actors/ovl_Door_Shutter/z_door_shutter.h"
#include "overlays/actors/ovl_Obj_Oshihiki/z_obj_oshihiki.h"
#include "overlays/actors/ovl_Obj_Switch/z_obj_switch.h"
#include "overlays/actors/ovl_Bg_F40_Flift/z_bg_f40_flift.h"

#include "sa_abi/checks.h"
