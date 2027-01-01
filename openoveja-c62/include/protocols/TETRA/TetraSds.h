/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_TETRA_SDS_H
#define OPENRTX_TETRA_SDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tetra/tetra_sds.h>

/*
 * Text messages of a dispatch system (seen on the TTC's network, from
 * 5398) come as simple text (protocol 2) with 6 bytes of its own before the
 * words: the same 6 bytes its data messages are made of alone. Read as
 * text, they showed as junk ("?`dl#j All runs eastbound..."). Real text
 * does not start with bytes that are not printable, so those 6 bytes are
 * skipped when any of them is not.
 */
#define TETRA_SDS_VENDOR_HEADER 6

/** Byte i of a text message's text */
static inline unsigned tetraSds_octet(const struct tetra_sds_text *t,
                                      unsigned i)
{
    unsigned bit = t->start + 8 * i;
    return (unsigned)((t->data[bit / 8] << (bit % 8)
                       | (bit % 8 ? t->data[bit / 8 + 1] >> (8 - bit % 8) : 0))
                      & 0xff);
}

/**
 * Skip the dispatch system's header before the text, if there is one.
 *
 * @param t: the text, moved past the header.
 * @param header: where to put the bytes skipped, TETRA_SDS_VENDOR_HEADER of
 * them, or NULL.
 * @return true if a header was skipped.
 */
static inline bool tetraSds_skipHeader(struct tetra_sds_text *t,
                                       uint8_t *header)
{
    if (t->protocol_id != TETRA_PID_SIMPLE_TEXT || t->coding == TETRA_TCS_GSM7
        || t->coding == TETRA_TCS_UCS2
        || t->nbits / 8 <= TETRA_SDS_VENDOR_HEADER)
        return false;

    bool binary = false;
    for (unsigned i = 0; i < TETRA_SDS_VENDOR_HEADER; i++) {
        unsigned o = tetraSds_octet(t, i);
        if (header != NULL)
            header[i] = (uint8_t)o;
        if (o < 0x20 || o >= 0x7f)
            binary = true;
    }
    if (!binary)
        return false;
    t->start += 8 * TETRA_SDS_VENDOR_HEADER;
    t->nbits -= 8 * TETRA_SDS_VENDOR_HEADER;
    return true;
}

/*
 * After the header, the dispatch system also sends one byte alone, to each
 * bus in turn ("$", "+", "Z": its pings, seen 2026-12-07), which read as a
 * message of one letter. Its messages are words: after a header, a text is
 * taken as one only with TETRA_SDS_MIN_WORDS characters that are not
 * spaces.
 */
#define TETRA_SDS_MIN_WORDS 3

/**
 * Whether a decoded text is a message to show: printable, white space
 * aside, and after a dispatch header long enough to be words.
 *
 * @param utf8: the text, as decoded.
 * @param header: a dispatch header was skipped before it.
 */
static inline bool tetraSds_isText(const char *utf8, bool header)
{
    unsigned letters = 0;
    for (const unsigned char *p = (const unsigned char *)utf8; *p; p++) {
        if (*p < 0x20 && *p != '\n' && *p != '\r' && *p != '\t')
            return false;
        if (*p > 0x20)
            letters++;
    }
    return letters >= (header ? TETRA_SDS_MIN_WORDS : 1u);
}

/** Drop the spaces at the start of a text, in place */
static inline void tetraSds_trim(char *text)
{
    size_t skip = 0;
    while (text[skip] == ' ')
        skip++;
    if (skip == 0)
        return;
    size_t i = 0;
    for (; text[skip + i] != '\0'; i++)
        text[i] = text[skip + i];
    text[i] = '\0';
}

#endif /* OPENRTX_TETRA_SDS_H */
