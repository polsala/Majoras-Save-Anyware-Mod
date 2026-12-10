// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#include "sa_participant.h"
#include "modding.h"

static SaParticipant participants[SA_PARTICIPANT_MAX];
static SaParticipantVerify verifiers[SA_PARTICIPANT_MAX];
static unsigned participant_count;
static bool locked;

static const SaParticipant* participant_by_id(u32 id) {
    for (unsigned i = 0; i < participant_count; ++i) {
        if (participants[i].identity == id) return &participants[i];
    }
    return NULL;
}

static int register_participant(const SaParticipant* participant, SaParticipantVerify verify) {
    if (locked || !participant || participant_count == SA_PARTICIPANT_MAX ||
        !participant->identity || !participant->schema || participant->required > 1 || !participant->capture ||
        !participant->validate || !participant->restore || participant_by_id(participant->identity) ||
        (participant->dependency && !participant_by_id(participant->dependency))) {
        return false;
    }
    participants[participant_count] = *participant;
    verifiers[participant_count++] = verify;
    return true;
}

RECOMP_EXPORT int sa_register_participant(unsigned api, const SaParticipant* participant) {
    return api == SA_PARTICIPANT_API && register_participant(participant, NULL);
}

RECOMP_EXPORT int sa_register_participant_phased(unsigned api, const SaParticipant* participant,
                                                 SaParticipantVerify verify) {
    return api == SA_PARTICIPANT_PHASE_API && verify && register_participant(participant, verify);
}

static const SaParticipantState* state_by_id(const SaParticipants* state, u32 id) {
    for (unsigned i = 0; i < state->count; ++i) {
        if (state->entries[i].identity == id) return &state->entries[i];
    }
    return NULL;
}

static bool available(const SaParticipant* participant, const SaParticipantState* value) {
    return value && participant && value->size && value->size <= SA_PARTICIPANT_DATA_MAX &&
           participant->schema == value->schema &&
           participant->validate(value->bytes, value->size);
}

int sa_participants_validate(const SaParticipants* state) {
    locked = true;
    if (state->count > SA_PARTICIPANT_MAX) return false;
    for (unsigned i = 0; i < state->count; ++i) {
        const SaParticipantState* value = &state->entries[i];
        if (!value->identity || !value->schema || value->required > 1 || !value->size ||
            value->size > SA_PARTICIPANT_DATA_MAX || state_by_id(state, value->identity) != value) return false;
        const SaParticipant* participant = participant_by_id(value->identity);
        if (!participant) {
            if (value->required) return false;
            continue;
        }
        if (!available(participant, value) ||
            (participant->dependency &&
             !available(participant_by_id(participant->dependency), state_by_id(state, participant->dependency)))) {
            return false;
        }
    }
    for (unsigned i = 0; i < participant_count; ++i) {
        if (participants[i].required && !state_by_id(state, participants[i].identity)) {
            return false;
        }
    }
    return true;
}

int sa_participants_capture(PlayState* play, SaParticipants* state) {
    locked = true;
    state->count = 0;
    for (unsigned i = 0; i < participant_count; ++i) {
        const SaParticipant* participant = &participants[i];
        SaParticipantState* value = &state->entries[state->count];
        if (participant->dependency && !state_by_id(state, participant->dependency)) {
            if (participant->required) return false;
            continue;
        }
        const unsigned n = participant->capture(play, value->bytes, sizeof(value->bytes));
        if (!n && !participant->required) continue;
        if (!n || n > sizeof(value->bytes) || !participant->validate(value->bytes, n)) return false;
        value->identity = participant->identity;
        value->schema = participant->schema;
        value->required = participant->required;
        value->size = n;
        state->count++;
    }
    return true;
}

int sa_participants_restore(PlayState* play, const SaParticipants* state, u32* failed) {
    // Registration order satisfies dependencies, regardless of record order in the file.
    for (unsigned i = 0; i < participant_count; ++i) {
        const SaParticipant* participant = &participants[i];
        const SaParticipantState* value = state_by_id(state, participant->identity);
        if (!value) continue;
        if (!participant->restore(play, value->bytes, value->size)) {
            *failed = participant->identity;
            return false;
        }
    }
    return true;
}

int sa_participants_verify(PlayState* play, const SaParticipants* state, SaParticipantPhase phase, u32* failed) {
    for (unsigned i = 0; i < participant_count; ++i) {
        const SaParticipant* participant = &participants[i];
        const SaParticipantState* value = state_by_id(state, participant->identity);
        if (!value) continue;
        if (phase == SA_PARTICIPANT_AFTER_SIMULATION && verifiers[i]) {
            if (verifiers[i](play, value->bytes, value->size, phase)) continue;
            *failed = participant->identity;
            return false;
        }
        u8 observed[SA_PARTICIPANT_DATA_MAX];
        const unsigned n = participant->capture(play, observed, sizeof(observed));
        if (!n || n > sizeof(observed) || !participant->validate(observed, n) ||
            (phase == SA_PARTICIPANT_AFTER_RESTORE &&
             (n != value->size || bcmp(observed, (void*)value->bytes, n))) ||
            (verifiers[i] && !verifiers[i](play, value->bytes, value->size, phase))) {
            *failed = participant->identity;
            return false;
        }
    }
    return true;
}
