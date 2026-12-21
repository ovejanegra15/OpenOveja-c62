/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/Crypto.hpp"
#include <cstring>

#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#else
#include <chrono>
#endif

using namespace M17;

static const uint8_t sbox[256] =
{
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static const uint8_t rcon[7] = { 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40 };

static constexpr int AES256_ROUNDS = 14;
static constexpr int ROUND_KEY_SIZE = 16 * (AES256_ROUNDS + 1);   // 240 bytes

static inline uint8_t xtime(uint8_t a)
{
    return static_cast< uint8_t >((a << 1) ^ ((a & 0x80) ? 0x1b : 0x00));
}

static void expandKey(const uint8_t key[32], uint8_t rk[ROUND_KEY_SIZE])
{
    memcpy(rk, key, 32);

    for(int i = 8; i < 4 * (AES256_ROUNDS + 1); i++)
    {
        uint8_t t[4];
        memcpy(t, &rk[4 * (i - 1)], 4);

        if((i % 8) == 0)
        {
            // RotWord + SubWord + Rcon
            uint8_t tmp = t[0];
            t[0] = sbox[t[1]] ^ rcon[(i / 8) - 1];
            t[1] = sbox[t[2]];
            t[2] = sbox[t[3]];
            t[3] = sbox[tmp];
        }
        else if((i % 8) == 4)
        {
            for(int j = 0; j < 4; j++) t[j] = sbox[t[j]];
        }

        for(int j = 0; j < 4; j++)
            rk[4 * i + j] = rk[4 * (i - 8) + j] ^ t[j];
    }
}

static void encryptBlock(const uint8_t rk[ROUND_KEY_SIZE], const uint8_t in[16],
                         uint8_t out[16])
{
    uint8_t s[16];
    for(int i = 0; i < 16; i++) s[i] = in[i] ^ rk[i];

    for(int round = 1; round <= AES256_ROUNDS; round++)
    {
        // SubBytes
        for(int i = 0; i < 16; i++) s[i] = sbox[s[i]];

        // ShiftRows (state is column major: s[row + 4 * col])
        uint8_t t[16];
        for(int c = 0; c < 4; c++)
            for(int r = 0; r < 4; r++)
                t[r + 4 * c] = s[r + 4 * ((c + r) % 4)];
        memcpy(s, t, 16);

        // MixColumns, skipped in the last round
        if(round != AES256_ROUNDS)
        {
            for(int c = 0; c < 4; c++)
            {
                uint8_t *col = &s[4 * c];
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t all = a0 ^ a1 ^ a2 ^ a3;
                col[0] = a0 ^ all ^ xtime(a0 ^ a1);
                col[1] = a1 ^ all ^ xtime(a1 ^ a2);
                col[2] = a2 ^ all ^ xtime(a2 ^ a3);
                col[3] = a3 ^ all ^ xtime(a3 ^ a0);
            }
        }

        // AddRoundKey
        for(int i = 0; i < 16; i++) s[i] ^= rk[16 * round + i];
    }

    memcpy(out, s, 16);
}

void Crypto::aes256EncryptBlock(const uint8_t key[32], const uint8_t in[16],
                                uint8_t out[16])
{
    uint8_t rk[ROUND_KEY_SIZE];
    expandKey(key, rk);
    encryptBlock(rk, in, out);
}

/*
 * Build-time key handling
 */

static uint8_t roundKeys[ROUND_KEY_SIZE];
static bool    keyReady  = false;
static bool    keyParsed = false;

#ifdef M17_AES_KEY_HEX
static int hexValue(char c)
{
    if((c >= '0') && (c <= '9')) return c - '0';
    if((c >= 'a') && (c <= 'f')) return c - 'a' + 10;
    if((c >= 'A') && (c <= 'F')) return c - 'A' + 10;
    return -1;
}
#endif

static void loadKey()
{
    if(keyParsed) return;
    keyParsed = true;

#ifdef M17_AES_KEY_HEX
    const char *hex = M17_AES_KEY_HEX;
    if(strlen(hex) != 64) return;

    uint8_t key[32];
    for(int i = 0; i < 32; i++)
    {
        int hi = hexValue(hex[2 * i]);
        int lo = hexValue(hex[2 * i + 1]);
        if((hi < 0) || (lo < 0)) return;
        key[i] = static_cast< uint8_t >((hi << 4) | lo);
    }

    expandKey(key, roundKeys);
    memset(key, 0, sizeof(key));
    keyReady = true;
#endif
}

bool Crypto::available()
{
    loadKey();
    return keyReady;
}

/*
 * IV generation
 */

static uint64_t rngState = 0x6a09e667f3bcc908ULL;

static uint64_t splitmix64()
{
    rngState += 0x9e3779b97f4a7c15ULL;
    uint64_t z = rngState;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static void gatherEntropy(uint32_t& seconds, uint32_t& cycles)
{
#ifdef __ZEPHYR__
    seconds = static_cast< uint32_t >(k_uptime_get() / 1000);
    cycles  = k_cycle_get_32();
#else
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    auto ns  = std::chrono::duration_cast< std::chrono::nanoseconds >(now).count();
    seconds  = static_cast< uint32_t >(ns / 1000000000LL);
    cycles   = static_cast< uint32_t >(ns);
#endif
}

void Crypto::generateIv(uint8_t *iv)
{
    uint32_t seconds, cycles;
    gatherEntropy(seconds, cycles);

    // Fold the new entropy into the PRNG state, then draw the random part.
    rngState ^= (static_cast< uint64_t >(seconds) << 32) | cycles;
    uint64_t r1 = splitmix64();
    uint64_t r2 = splitmix64();

    // Bytes 0..3: timestamp (seconds since boot), big endian
    iv[0] = (seconds >> 24) & 0xFF;
    iv[1] = (seconds >> 16) & 0xFF;
    iv[2] = (seconds >> 8)  & 0xFF;
    iv[3] =  seconds        & 0xFF;

    // Bytes 4..13: 80 pseudo random bits
    for(int i = 0; i < 8; i++) iv[4 + i] = (r1 >> (8 * i)) & 0xFF;
    for(int i = 0; i < 2; i++) iv[12 + i] = (r2 >> (8 * i)) & 0xFF;
}

bool Crypto::crypt(const uint8_t *iv, uint16_t frameNumber, uint8_t *payload)
{
    loadKey();
    if(keyReady == false) return false;

    uint8_t counter[16];
    memcpy(counter, iv, IV_SIZE);
    frameNumber &= 0x7FFF;
    counter[14] = frameNumber >> 8;
    counter[15] = frameNumber & 0xFF;

    uint8_t keystream[16];
    encryptBlock(roundKeys, counter, keystream);

    for(size_t i = 0; i < PAYLOAD_SIZE; i++)
        payload[i] ^= keystream[i];

    return true;
}
