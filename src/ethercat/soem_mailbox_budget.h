// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Installed in ecx_contextt::userdata only while the I/O owner services a
// cyclic CoE transfer. Outside that scope SOEM uses its usual timeouts.
typedef struct {
    const void *owner;
    int (*remaining_us)(const void *owner);
    int interrupted;
} niceecatm_mbx_budget;

static inline int niceecatm_mbx_timeout(niceecatm_mbx_budget *budget, int requested)
{
    if (!budget) return requested;
    if (budget->interrupted) return 0;
    const int remaining = budget->remaining_us(budget->owner);
    if (remaining <= 0) {
        budget->interrupted = 1;
        return 0;
    }
    return remaining < requested ? remaining : requested;
}
