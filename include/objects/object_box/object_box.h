// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_OBJECT_BOX_H
#define SA_OBJECT_BOX_H

/* The asset XML declares four chest limbs after OBJECT_BOX_CHEST_LIMB_NONE.
 * The actor header needs the enum bound. Game assets are supplied by the runtime. */
enum { OBJECT_BOX_CHEST_LIMB_MAX = 5 };

#endif
