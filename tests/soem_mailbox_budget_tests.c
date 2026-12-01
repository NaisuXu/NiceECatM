// Copyright (C) 2026 Naisu Xu
// SPDX-License-Identifier: GPL-3.0-only

// Exercise the generated SOEM link-layer mailbox functions on fake ESC
// registers. Nothing opens a network interface in this test.
#include <stdio.h>
#include <stdlib.h>
#define ecx_FPRD test_fprd
#define ecx_FPWR test_fpwr
#include "ec_main.c"

static int checks_failed, wire_reads, wire_writes, service_calls, interrupt_at;
static int ready_after, write_result;
#define CHECK(expr) do { if (!(expr)) {fprintf(stderr, "line %d: %s\n", __LINE__, #expr); ++checks_failed;} } while (0)

static int service_cycle(const void *unused)
{
    (void)unused;
    ++service_calls;
    return interrupt_at && service_calls >= interrupt_at ? 0 : 80;
}

int test_fprd(ecx_portt *port, uint16 adp, uint16 ado, uint16 len, void *data, int timeout)
{
    (void)port; (void)adp;
    CHECK(timeout == 80);
    ++wire_reads;
    memset(data, 0, len);
    if (ado == ECT_REG_SM1STAT) {
        *(uint8 *)data = wire_reads >= ready_after ? 8 : 0;
    } else {
        CHECK(ado == 0x1080);
        ec_mbxheadert *header = data;
        header->mbxtype = ECT_MBXT_COE;
        header->length = htoes(10);
    }
    return 1;
}

int test_fpwr(ecx_portt *port, uint16 adp, uint16 ado, uint16 len, void *data, int timeout)
{
    (void)port; (void)adp; (void)len; (void)data;
    CHECK(ado == 0x1000 && timeout == 80);
    ++wire_writes;
    return write_result;
}

int main(void)
{
    ecx_contextt *context = calloc(1, sizeof(*context));
    if (!context) return 1;
    ecx_initmbxpool(context);
    ec_slavet *slave = &context->slavelist[1];
    slave->state = EC_STATE_OPERATIONAL;
    slave->mbx_l = slave->mbx_rl = 128;
    slave->mbx_wo = 0x1000; slave->mbx_ro = 0x1080;
    niceecatm_mbx_budget budget = { NULL, service_cycle, 0 };
    context->userdata = &budget;

    ready_after = 5;
    ec_mbxbuft *response = NULL;
    CHECK(ecx_mbxreceive(context, 1, &response, 250000) == 1);
    CHECK(wire_reads == 6 && service_calls >= wire_reads && response);
    if (response) ecx_dropmbx(context, response);

    wire_reads = service_calls = 0;
    ready_after = 1000;
    interrupt_at = 3;
    response = NULL;
    CHECK(ecx_mbxreceive(context, 1, &response, 250000) <= 0);
    CHECK(wire_reads == 1 && !response && budget.interrupted);
    CHECK(ecx_mbxsend(context, 1, ecx_getmbx(context), EC_TIMEOUTTXM) == 0);
    CHECK(wire_writes == 0 && context->mbxpool.listcount == EC_MBXPOOLSIZE);

    budget.interrupted = interrupt_at = 0;
    write_result = EC_NOFRAME;
    CHECK(ecx_mbxsend(context, 1, ecx_getmbx(context), EC_TIMEOUTTXM) == 0);
    CHECK(wire_writes == 1 && context->mbxpool.listcount == EC_MBXPOOLSIZE);
    osal_mutex_destroy(context->mbxpool.mbxmutex);
    free(context);
    return checks_failed != 0;
}
