// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_PARTICIPANT_H
#define SA_PARTICIPANT_H

#ifdef SA_PRODUCTION_ABI
#include "sa_abi/guest.h"
#else
#include "global.h"
#endif
#include "sa_format.h"

enum {
    SA_PARTICIPANT_API = 1,
    SA_PARTICIPANT_PHASE_API = 2,
    SA_PARTICIPANT_MAX = SA_PARTICIPANT_RECORDS_MAX,
    SA_PARTICIPANT_DATA_MAX = SA_PARTICIPANT_RECORD_MAX
};

typedef struct SaParticipant {
    u32 identity;
    u32 dependency;
    u16 schema;
    u8 required;
    /* Return the number of bytes written, or zero when no state can be saved. */
    unsigned (*capture)(PlayState* play, u8* output, unsigned capacity);
    int (*validate)(const u8* data, unsigned size);
    int (*restore)(PlayState* play, const u8* data, unsigned size);
} SaParticipant;

/* Register during recomp_on_init through RECOMP_IMPORT("polsala_save_anywhere", ...).
 * A nonzero dependency must register first. State is bounded, semantic, and pointer-free. */
int sa_register_participant(unsigned api, const SaParticipant* participant);

typedef enum SaParticipantPhase {
    SA_PARTICIPANT_AFTER_RESTORE,
    SA_PARTICIPANT_AFTER_SIMULATION
} SaParticipantPhase;

/* Verification is read-only. Compare live state against this checkpoint's data
 * and account for exactly one neutral gameplay update in AFTER_SIMULATION. */
typedef int (*SaParticipantVerify)(PlayState* play, const u8* data, unsigned size, SaParticipantPhase phase);
int sa_register_participant_phased(unsigned api, const SaParticipant* participant, SaParticipantVerify verify);

typedef struct SaParticipantState {
    u32 identity;
    u16 schema;
    u8 required;
    u8 size;
    u8 bytes[SA_PARTICIPANT_DATA_MAX];
} SaParticipantState;

typedef struct SaParticipants {
    unsigned count;
    SaParticipantState entries[SA_PARTICIPANT_MAX];
} SaParticipants;

int sa_participants_capture(PlayState* play, SaParticipants* state);
int sa_participants_validate(const SaParticipants* state);
int sa_participants_restore(PlayState* play, const SaParticipants* state, u32* failed);
int sa_participants_verify(PlayState* play, const SaParticipants* state, SaParticipantPhase phase, u32* failed);

#endif
