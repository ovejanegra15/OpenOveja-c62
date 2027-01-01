/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef C62_KEYS_H
#define C62_KEYS_H

/*
 * The compiled-in descrambler keyring, as plain text for keyring_loadText()
 * (core/keyring.h). Generated from the C62_KEYS build option; empty when it
 * is unset. See c62_keys_gen.cpp.in.
 */
extern const char c62KeysText[];

#endif /* C62_KEYS_H */
