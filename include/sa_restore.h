// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_RESTORE_H
#define SA_RESTORE_H

/* One attempt owns the PlayState handoff. A failed target can hand off once to recovery. */
typedef enum SaRestorePhase {
    SA_RESTORE_IDLE,
    SA_RESTORE_BACKUP,
    SA_RESTORE_DESTROY,
    SA_RESTORE_INIT,
    SA_RESTORE_WORLD,
    SA_RESTORE_VERIFY,
    SA_RESTORE_STABILIZE,
    SA_RESTORE_ROLLBACK,
    SA_RESTORE_REQUIRED,
    SA_RESTORE_TITLE
} SaRestorePhase;

typedef enum SaRestoreEvent {
    SA_RESTORE_START,
    SA_RESTORE_DESTROYED,
    SA_RESTORE_INITIALIZING,
    SA_RESTORE_INITIALIZED,
    SA_RESTORE_SIMULATE,
    SA_RESTORE_VERIFIED,
    SA_RESTORE_REJECTED,
    SA_RESTORE_TRANSITION_FAILED,
    SA_RESTORE_HANDOFF_LOST,
    SA_RESTORE_RETRY_RECOVERY,
    SA_RESTORE_RETURN_TITLE,
    SA_RESTORE_TITLE_DISPATCHED
} SaRestoreEvent;

typedef struct SaRestoreState {
    SaRestorePhase phase;
    int rolling_back;
} SaRestoreState;

typedef enum SaFlashRequest {
    SA_FLASH_NONE,
    SA_FLASH_ACCEPTED,
    SA_FLASH_REFUSED
} SaFlashRequest;

typedef struct SaFlashGuard {
    SaFlashRequest request;
    int inhibited;
    int denied;
} SaFlashGuard;

/* A rejected request stays rejected after handoff until the stock caller joins it. */
static inline void sa_flash_submit(SaFlashGuard* guard) {
    guard->request = guard->inhibited ? SA_FLASH_REFUSED : SA_FLASH_ACCEPTED;
    if (guard->inhibited) guard->denied = 1;
}

static inline int sa_flash_begin(SaFlashGuard* guard) {
    if (guard->request == SA_FLASH_ACCEPTED) return 0;
    guard->inhibited = 1;
    guard->denied = 0;
    return 1;
}

static inline int sa_flash_may_write(SaFlashGuard* guard) {
    if (!guard->inhibited && guard->request == SA_FLASH_ACCEPTED) return 1;
    if (guard->inhibited) guard->denied = 1;
    return 0;
}

static inline int sa_restore_step(SaRestoreState* state, SaRestoreEvent event) {
    SaRestorePhase next;
    switch (state->phase) {
        case SA_RESTORE_IDLE:
            if (event != SA_RESTORE_START) return 0;
            state->rolling_back = 0;
            next = SA_RESTORE_DESTROY;
            break;
        case SA_RESTORE_DESTROY:
            if (event == SA_RESTORE_TRANSITION_FAILED) {
                next = state->rolling_back ? SA_RESTORE_REQUIRED : SA_RESTORE_IDLE;
            } else if (event == SA_RESTORE_DESTROYED) {
                next = SA_RESTORE_INIT;
            } else if (event == SA_RESTORE_HANDOFF_LOST) {
                next = SA_RESTORE_REQUIRED;
            } else {
                return 0;
            }
            break;
        case SA_RESTORE_INIT:
            if (event == SA_RESTORE_INITIALIZING) {
                next = SA_RESTORE_WORLD;
            } else if (event == SA_RESTORE_HANDOFF_LOST) {
                next = SA_RESTORE_REQUIRED;
            } else {
                return 0;
            }
            break;
        case SA_RESTORE_WORLD:
        case SA_RESTORE_VERIFY:
        case SA_RESTORE_STABILIZE:
            if (event == SA_RESTORE_REJECTED) {
                next = state->rolling_back ? SA_RESTORE_REQUIRED : SA_RESTORE_ROLLBACK;
            } else if (event == SA_RESTORE_HANDOFF_LOST) {
                next = SA_RESTORE_REQUIRED;
            } else if (state->phase == SA_RESTORE_WORLD && event == SA_RESTORE_INITIALIZED) {
                next = SA_RESTORE_VERIFY;
            } else if (state->phase == SA_RESTORE_VERIFY && event == SA_RESTORE_SIMULATE) {
                next = SA_RESTORE_STABILIZE;
            } else if (state->phase == SA_RESTORE_STABILIZE && event == SA_RESTORE_VERIFIED) {
                next = SA_RESTORE_IDLE;
            } else {
                return 0;
            }
            break;
        case SA_RESTORE_ROLLBACK:
            if (event == SA_RESTORE_HANDOFF_LOST) {
                next = SA_RESTORE_REQUIRED;
            } else if (event == SA_RESTORE_START) {
                state->rolling_back = 1;
                next = SA_RESTORE_DESTROY;
            } else {
                return 0;
            }
            break;
        case SA_RESTORE_REQUIRED:
            if (event == SA_RESTORE_RETRY_RECOVERY) {
                next = SA_RESTORE_ROLLBACK;
            } else if (event == SA_RESTORE_RETURN_TITLE) {
                next = SA_RESTORE_TITLE;
            } else {
                return 0;
            }
            break;
        case SA_RESTORE_TITLE:
            if (event == SA_RESTORE_TITLE_DISPATCHED) {
                next = SA_RESTORE_IDLE;
            } else if (event == SA_RESTORE_HANDOFF_LOST) {
                next = SA_RESTORE_REQUIRED;
            } else {
                return 0;
            }
            break;
        default:
            return 0;
    }
    state->phase = next;
    return 1;
}

#endif
