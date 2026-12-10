// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SA_DEFERRED_H
#define SA_DEFERRED_H

typedef enum SaDeferredDecision {
    SA_DEFER_WAIT,
    SA_DEFER_EXPIRED,
    SA_DEFER_STALE,
    SA_DEFER_CAPTURE
} SaDeferredDecision;

static inline SaDeferredDecision sa_deferred_decision(unsigned long long now, unsigned long long deadline,
                                                     unsigned current_session, unsigned request_session,
                                                     int paused_or_busy, int capture_ready) {
    if (current_session != request_session) {
        return SA_DEFER_STALE;
    }
    if (now >= deadline) {
        return SA_DEFER_EXPIRED;
    }
    return !paused_or_busy && capture_ready ? SA_DEFER_CAPTURE : SA_DEFER_WAIT;
}

#endif
