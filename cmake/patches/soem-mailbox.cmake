# Copyright (C) 2026 Naisu Xu
# SPDX-License-Identifier: GPL-3.0-only

# Bound individual mailbox datagrams and polling delays on the cyclic I/O
# owner. Keep upstream's mailbox transport, repeat requests and buffer pool.
set(_mbx_original "${soem_SOURCE_DIR}/src/ec_main.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_mbx_original}")
file(READ "${_mbx_original}" _main)
string(REPLACE "\r\n" "\n" _main "${_main}")
string(SHA256 _hash "${_main}")
if(NOT _hash STREQUAL "8eecadfde5239a927626b301b7eb4f7e603f31ec5df30bfeead213cc4fab5785")
  message(FATAL_ERROR "Review mailbox scheduling changes for this SOEM ec_main.c revision")
endif()
string(FIND "${_main}" "int ecx_readmbxstatus(" _start)
string(FIND "${_main}" "/** Send ENI mailbox protocol initcmds" _end)
math(EXPR _len "${_end} - ${_start}")
string(SUBSTRING "${_main}" 0 ${_start} _prefix)
string(SUBSTRING "${_main}" ${_start} ${_len} _mbx)
string(SUBSTRING "${_main}" ${_end} -1 _suffix)
string(REPLACE "ecx_FPRD(&context->port," "niceecatm_mbx_read(context," _mbx "${_mbx}")
string(REPLACE "ecx_FPWR(&context->port," "niceecatm_mbx_write(context," _mbx "${_mbx}")
string(REPLACE "osal_usleep(EC_LOCALDELAY)" "niceecatm_mbx_delay(context, EC_LOCALDELAY)" _mbx "${_mbx}")
string(REPLACE "osal_timer_is_expired(&timer)" "niceecatm_mbx_expired(context, &timer)" _mbx "${_mbx}")
# A canceled or timed-out FPRD need not fill its output.
string(REPLACE "uint16 hu16;" "uint16 hu16 = 0;" _mbx "${_mbx}")
# Receiving no reply to an online mailbox write leaves its outcome unknown.
# Avoid replaying that buffer after its short cyclic wire budget expired.
string(REPLACE "if ((wkc <= 0) && ecx_mbxempty"
               "if ((wkc <= 0) && (!context->userdata || wkc == 0) && ecx_mbxempty" _mbx "${_mbx}")
file(CONFIGURE OUTPUT "${NICEECATM_SOEM_PATCHED_SOURCE_DIR}/ec_main.c"
  CONTENT "${_prefix}#include \"soem_mailbox_io.h\"\n${_mbx}${_suffix}" @ONLY)
