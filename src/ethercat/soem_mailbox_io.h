// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

// Included in the generated copy of SOEM's ec_main.c. Restrict the hooks
// to mailbox transactions so a nested PDO exchange never re-enters them.
#include "soem_mailbox_budget.h"

static int niceecatm_mbx_read(ecx_contextt *context, uint16 adp, uint16 ado,
                              uint16 length, void *data, int timeout)
{
    timeout = niceecatm_mbx_timeout(context->userdata, timeout);
    return timeout > 0 ? ecx_FPRD(&context->port, adp, ado, length, data, timeout) : EC_NOFRAME;
}

static int niceecatm_mbx_write(ecx_contextt *context, uint16 adp, uint16 ado,
                               uint16 length, void *data, int timeout)
{
    // An online send with no reply has an uncertain result. Use a single
    // link wait (srconfirm may resend when given more than EC_TIMEOUTRET).
    if (context->userdata && timeout > EC_TIMEOUTRET) timeout = EC_TIMEOUTRET;
    timeout = niceecatm_mbx_timeout(context->userdata, timeout);
    return timeout > 0 ? ecx_FPWR(&context->port, adp, ado, length, data, timeout) : EC_NOFRAME;
}

static void niceecatm_mbx_delay(ecx_contextt *context, int delay)
{
    delay = niceecatm_mbx_timeout(context->userdata, delay);
    if (delay > 0) osal_usleep(delay);
}

static int niceecatm_mbx_expired(ecx_contextt *context, osal_timert *timer)
{
    const niceecatm_mbx_budget *budget = context->userdata;
    return (budget && budget->interrupted) || osal_timer_is_expired(timer);
}
