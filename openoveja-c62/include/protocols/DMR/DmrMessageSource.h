/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_MESSAGE_SOURCE_H
#define DMR_MESSAGE_SOURCE_H

#include "core/messages.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Short messages of DMR: the packets of OpMode_DMR (DmrSms.h) to the inbox */
extern const struct messageSrc dmr_sms_src;

#ifdef __cplusplus
}
#endif

#endif /* DMR_MESSAGE_SOURCE_H */
