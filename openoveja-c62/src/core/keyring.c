/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/keyring.h"
#include <string.h>
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif

static struct keyringEntry entries[KEYRING_MAX_ENTRIES];
static size_t nEntries;

void keyring_clear(void)
{
    nEntries = 0;
}

size_t keyring_count(void)
{
    return nEntries;
}

bool keyring_add(uint8_t proto, uint8_t keyId, uint8_t alg, const uint8_t *key,
                 uint8_t keyLen)
{
    if (nEntries >= KEYRING_MAX_ENTRIES || keyLen > KEYRING_KEY_BYTES
        || (keyLen != 0 && key == NULL))
        return false;

    struct keyringEntry *e = &entries[nEntries];
    e->proto = proto;
    e->keyId = keyId;
    e->alg = alg;
    e->keyLen = keyLen;
    memset(e->key, 0, sizeof(e->key));
    if (keyLen != 0)
        memcpy(e->key, key, keyLen);
    nEntries++;
    return true;
}

const struct keyringEntry *keyring_at(size_t index)
{
    return (index < nEntries) ? &entries[index] : NULL;
}

const struct keyringEntry *keyring_lookup(uint8_t proto, uint8_t keyId)
{
    for (size_t i = 0; i < nEntries; i++) {
        if (entries[i].proto == proto && entries[i].keyId == keyId)
            return &entries[i];
    }
    return NULL;
}

const struct keyringEntry *keyring_find(uint8_t proto, uint8_t keyId,
                                        int channel)
{
#ifdef CONFIG_CHLIST
    static struct keyringEntry fromList;
    uint8_t alg, key[KEYRING_KEY_BYTES];
    size_t ch = (channel < 0) ? CHLIST_KEY_EVERY : (size_t)channel;
    if (chlist_key(ch, proto, keyId, &alg, key)) {
        fromList.proto = proto;
        fromList.keyId = keyId;
        fromList.alg = alg;
        switch (alg) {
            case KEYRING_ALG_NXDN_SCRAMBLER:
                fromList.keyLen = 2;
                break;
            case KEYRING_ALG_MOTO_BP:
                fromList.keyLen = 1;
                break;
            case KEYRING_ALG_TEA1:
            case KEYRING_ALG_TEA2:
            case KEYRING_ALG_TEA3:
                fromList.keyLen = KEYRING_TEA_BYTES;
                break;
            default:
                fromList.keyLen = KEYRING_EP_BYTES;
                break;
        }
        memset(fromList.key, 0, sizeof(fromList.key));
        memcpy(fromList.key, key, fromList.keyLen);
        return &fromList;
    }
#else
    (void)channel;
#endif
    return keyring_lookup(proto, keyId);
}

/* --- Plain-text parsing ------------------------------------------------- */

struct token {
    const char *s;
    size_t len;
};

/* The next whitespace-separated token of *p, advancing *p past it. */
static bool nextToken(const char **p, struct token *t)
{
    const char *s = *p;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s == '\0')
        return false;
    t->s = s;
    while (*s != '\0' && *s != ' ' && *s != '\t')
        s++;
    t->len = (size_t)(s - t->s);
    *p = s;
    return true;
}

static bool tokenIs(const struct token *t, const char *word)
{
    return strlen(word) == t->len && strncmp(t->s, word, t->len) == 0;
}

/* A decimal token into v, within [0, max]. */
static bool parseDec(const struct token *t, unsigned long max, unsigned long *v)
{
    unsigned long n = 0;
    if (t->len == 0)
        return false;
    for (size_t i = 0; i < t->len; i++) {
        if (t->s[i] < '0' || t->s[i] > '9')
            return false;
        n = n * 10 + (unsigned long)(t->s[i] - '0');
        if (n > max)
            return false;
    }
    *v = n;
    return true;
}

static int hexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* A scrambler seed token (decimal, or 0x hex) into [0, 32767]. */
static bool parseSeed(const struct token *t, unsigned long *v)
{
    if (t->len > 2 && t->s[0] == '0' && (t->s[1] == 'x' || t->s[1] == 'X')) {
        unsigned long n = 0;
        for (size_t i = 2; i < t->len; i++) {
            int d = hexDigit(t->s[i]);
            if (d < 0)
                return false;
            n = n * 16 + (unsigned long)d;
            if (n > 0x7FFF)
                return false;
        }
        *v = n;
        return t->len > 2;
    }
    return parseDec(t, 0x7FFF, v);
}

/* An Enhanced Privacy key token (1..10 hex digits) into 5 bytes, MSB first. */
static bool parseEpKey(const struct token *t, uint8_t *key)
{
    uint64_t v = 0;
    if (t->len == 0 || t->len > 10)
        return false;
    for (size_t i = 0; i < t->len; i++) {
        int d = hexDigit(t->s[i]);
        if (d < 0)
            return false;
        v = (v << 4) | (uint64_t)d;
    }
    for (int i = 0; i < KEYRING_EP_BYTES; i++)
        key[i] = (uint8_t)(v >> (8 * (KEYRING_EP_BYTES - 1 - i)));
    return true;
}

/* A TETRA TEA key token (exactly 20 hex digits) into 10 bytes, MSB first. */
static bool parseTeaKey(const struct token *t, uint8_t *key)
{
    if (t->len != 2 * KEYRING_TEA_BYTES)
        return false;
    for (int i = 0; i < KEYRING_TEA_BYTES; i++) {
        int hi = hexDigit(t->s[2 * i]);
        int lo = hexDigit(t->s[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        key[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* Parse one non-comment line into *out. False on any malformed field. */
static bool parseLine(const char *line, struct keyringEntry *out)
{
    struct token proto, alg, id, key;
    const char *p = line;
    unsigned long idv;

    if (!nextToken(&p, &proto) || !nextToken(&p, &alg) || !nextToken(&p, &id)
        || !nextToken(&p, &key))
        return false;
    {
        struct token extra;
        if (nextToken(&p, &extra))
            return false; /* trailing junk */
    }

    if (tokenIs(&proto, "dmr"))
        out->proto = KEYRING_PROTO_DMR;
    else if (tokenIs(&proto, "nxdn"))
        out->proto = KEYRING_PROTO_NXDN;
    else if (tokenIs(&proto, "p25"))
        out->proto = KEYRING_PROTO_P25;
    else if (tokenIs(&proto, "tetra"))
        out->proto = KEYRING_PROTO_TETRA;
    else
        return false;

    if (!parseDec(&id, 255, &idv))
        return false;
    out->keyId = (uint8_t)idv;
    memset(out->key, 0, sizeof(out->key));

    if (tokenIs(&alg, "scrambler")) {
        unsigned long seed;
        if (!parseSeed(&key, &seed))
            return false;
        out->alg = KEYRING_ALG_NXDN_SCRAMBLER;
        out->keyLen = 2;
        out->key[0] = (uint8_t)(seed & 0xFF);
        out->key[1] = (uint8_t)((seed >> 8) & 0xFF);
    } else if (tokenIs(&alg, "bp")) {
        unsigned long idx;
        if (!parseDec(&key, 255, &idx) || idx == 0)
            return false;
        out->alg = KEYRING_ALG_MOTO_BP;
        out->keyLen = 1;
        out->key[0] = (uint8_t)idx;
    } else if (tokenIs(&alg, "ep")) {
        if (!parseEpKey(&key, out->key))
            return false;
        out->alg = KEYRING_ALG_DMR_EP;
        out->keyLen = KEYRING_EP_BYTES;
    } else if (tokenIs(&alg, "tea1") || tokenIs(&alg, "tea2")
               || tokenIs(&alg, "tea3")) {
        if (out->proto != KEYRING_PROTO_TETRA || !parseTeaKey(&key, out->key))
            return false;
        out->alg = (uint8_t)(KEYRING_ALG_TEA1 + (alg.s[3] - '1'));
        out->keyLen = KEYRING_TEA_BYTES;
    } else {
        return false;
    }
    /* TEA keys only for TETRA; the scramblers only for their own modes */
    if ((out->proto == KEYRING_PROTO_TETRA)
        != (out->alg >= KEYRING_ALG_TEA1))
        return false;
    return true;
}

int keyring_loadText(const char *text)
{
    struct keyringEntry parsed[KEYRING_MAX_ENTRIES];
    size_t n = 0;
    char line[128];

    if (text == NULL)
        return -1;

    const char *p = text;
    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '\n')
            len++;

        /* Copy the line (without its newline), skipping if it is too long */
        size_t copy = len < sizeof(line) ? len : sizeof(line) - 1;
        memcpy(line, p, copy);
        line[copy] = '\0';
        p += len;
        if (*p == '\n')
            p++;
        if (len >= sizeof(line))
            return -1;

        /* Blank or comment? */
        const char *q = line;
        while (*q == ' ' || *q == '\t')
            q++;
        if (*q == '\0' || *q == '#')
            continue;

        if (n >= KEYRING_MAX_ENTRIES)
            return -1;
        if (!parseLine(line, &parsed[n]))
            return -1;
        n++;
    }

    memcpy(entries, parsed, n * sizeof(entries[0]));
    nEntries = n;
    return (int)n;
}

#if !defined(__ZEPHYR__)
#include <stdio.h>

#define KEYRING_FILE_MAX 8192

static const char *sourcePath;

void keyring_setSource(const char *path)
{
    sourcePath = path;
}

int keyring_reload(void)
{
    if (sourcePath == NULL)
        return 0;

    FILE *f = fopen(sourcePath, "rb");
    if (f == NULL)
        return -1;

    static char buf[KEYRING_FILE_MAX];
    size_t got = fread(buf, 1, sizeof(buf) - 1, f);
    bool overflow = !feof(f);
    fclose(f);
    if (overflow)
        return -1;
    buf[got] = '\0';
    return keyring_loadText(buf);
}
#endif
