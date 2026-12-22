#include "core/nvmem_device.h"
/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenOveja-c62 Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Retevis C62 nonvolatile memory: settings and VFO in an emulated EEPROM
 * (eeep) on the CSK6 SPI flash, as on the CS7000.
 *
 * The flash also holds the firmware (executed in place), the DSP image and
 * the OEM factory resources, calibration included. Only the first 16 KiB of
 * the devicetree's storage_partition (0x2B0000, erased in every factory
 * dump examined) is used: eeep erases its whole partition when it finds no
 * valid page, so the partition below must stay inside storage_partition.
 */

#include <string.h>
#include <zephyr/storage/flash_map.h>
#include "interfaces/nvmem.h"
#include "core/nvmem_access.h"
#include "core/crc.h"
#include "core/chlist.h"
#include "drivers/NVM/eeep.h"
#include "drivers/NVM/flash_zephyr.h"

#define C62_EEEP_OFFSET FIXED_PARTITION_OFFSET(storage_partition)
#define C62_EEEP_SIZE (16 * 1024)

BUILD_ASSERT(C62_EEEP_SIZE <= FIXED_PARTITION_SIZE(storage_partition),
             "eeep area larger than the storage partition");

/* eeep record ids, as on the CS7000 */
#define EEEP_VFO 0x0001
#define EEEP_SETTINGS 0x0002

/*
 * The flash controller that holds storage_partition (the "flash" alias
 * names the memory node, which is not a device)
 */
static struct nvmInfo eflashInfo;
static const struct nvmDevice eflash = {
    .priv = FIXED_PARTITION_DEVICE(storage_partition),
    .ops = &zephyr_flash_ops,
    .info = &eflashInfo,
};
EEEP_DEVICE_DEFINE(eeep)

static const struct nvmPartition memPartitions[] = {
    {
        .offset = C62_EEEP_OFFSET, // eeep storage
        .size = C62_EEEP_SIZE,
    },
};

static const struct nvmDescriptor memAreas[] = {
    {
        .name = "SPI flash",
        .dev = &eflash,
        .baseAddr = 0x00000000,
        .size = 0x400000, // 4 MiB
        .nbPart = ARRAY_SIZE(memPartitions),
        .partitions = memPartitions,
    },
    {
        .name = "Virtual EEPROM",
        .dev = &eeep,
        .baseAddr = 0x00000000,
        .size = 0xFFFFFFFF, // No physical size
        .nbPart = 0,
        .partitions = NULL,
    },
};

const struct nvmTable nvmTab = {
    .areas = memAreas,
    .nbAreas = ARRAY_SIZE(memAreas),
};

/* CRCs of what is stored, to skip writes of unchanged data */
static uint16_t settingsCrc;
static uint16_t vfoCrc;
static bool ready;

void nvm_init()
{
    if (zephirFlash_init(&eflash) < 0)
        return;
    /*
     * eeep writes records of any length at any address, and rewrites a
     * record header to mark it valid. The devicetree gives a 4-byte write
     * block, but the CSK6 driver programs any byte range and the NOR flash
     * clears bits of programmed bytes: allow single bytes, as on the CS7000.
     */
    eflashInfo.write_size = 1;
    ready = eeep_init(&eeep, 0, 0) == 0;
}

void nvm_terminate()
{
    eeep_terminate(&eeep);
}

void nvm_readCalibData(void *buf)
{
    (void)buf;
}

void nvm_readHwInfo(hwInfo_t *info)
{
    (void)info;
}

int nvm_readVfoChannelData(channel_t *channel)
{
    if (!ready)
        return -1;

    memset(channel, 0x00, sizeof(channel_t));
    if (nvm_read(1, 0, EEEP_VFO, channel, sizeof(channel_t)) < 0)
        return -1;

    vfoCrc = crc_ccitt(channel, sizeof(channel_t));
    return 0;
}

int nvm_readSettings(settings_t *settings)
{
    if (!ready)
        return -1;

    memset(settings, 0x00, sizeof(settings_t));
    if (nvm_read(1, 0, EEEP_SETTINGS, settings, sizeof(settings_t)) < 0)
        return -1;

    settingsCrc = crc_ccitt(settings, sizeof(settings_t));
    return 0;
}

int nvm_writeSettings(const settings_t *settings)
{
    if (!ready)
        return -1;

    uint16_t crc = crc_ccitt(settings, sizeof(settings_t));
    if (crc == settingsCrc)
        return 0;
    if (nvm_write(1, 0, EEEP_SETTINGS, settings, sizeof(settings_t)) < 0)
        return -1;

    settingsCrc = crc;
    return 0;
}

int nvm_writeSettingsAndVfo(const settings_t *settings, const channel_t *vfo)
{
    if (!ready)
        return -1;

    uint16_t crc = crc_ccitt(vfo, sizeof(channel_t));
    if (crc != vfoCrc) {
        if (nvm_write(1, 0, EEEP_VFO, vfo, sizeof(channel_t)) < 0)
            return -1;
        vfoCrc = crc;
    }

    return nvm_writeSettings(settings);
}

#ifdef CONFIG_NXDN_RX
/*
 * NXDN trunk table, kept across power off in two banks after the eeep area,
 * as in Super62. Each bank has a header (magic, sequence, length, CRC-32)
 * followed by the table data. The newest valid bank wins.
 */
#define NXDN_BANK_SIZE (4 * 1024)
#define NXDN_BANK0 (C62_EEEP_OFFSET + C62_EEEP_SIZE + 2 * (8 * 1024))
#define NXDN_MAGIC 0x4e44584eu /* "NXDN" */

BUILD_ASSERT(C62_EEEP_SIZE + 2 * (8 * 1024) + 2 * NXDN_BANK_SIZE
                 <= FIXED_PARTITION_SIZE(storage_partition),
             "NXDN banks do not fit in the storage partition");

struct nxdnHeader {
    uint32_t magic;
    uint32_t seq;
    uint32_t len;
    uint32_t crc;
};

static uint32_t nxdnSeq;
static int8_t nxdnBank = -1; /* Bank holding the newest table, -1: none */
static bool nxdnScanned;

bool nvm_readNxdnTable(void *buf, size_t len)
{
    struct nxdnHeader h, best = { 0 };
    nxdnScanned = true;
    nxdnBank = -1;
    if (len > NXDN_BANK_SIZE - sizeof(h))
        return false;
    for (int b = 0; b < 2; b++) {
        uint32_t base = NXDN_BANK0 + (uint32_t)b * NXDN_BANK_SIZE;
        if (nvm_devRead(&eflash, base, &h, sizeof(h)) < 0)
            continue;
        if (h.magic != NXDN_MAGIC || h.len != len)
            continue;
        if (nxdnBank >= 0 && (int32_t)(h.seq - best.seq) <= 0)
            continue;
        if (nvm_devRead(&eflash, base + sizeof(h), buf, len) < 0
            || chlist_crc32(buf, len) != h.crc)
            continue;
        nxdnBank = (int8_t)b;
        best = h;
    }
    if (nxdnBank < 0)
        return false;
    nvm_devRead(&eflash,
                NXDN_BANK0 + (uint32_t)nxdnBank * NXDN_BANK_SIZE + sizeof(h),
                buf, len);
    nxdnSeq = best.seq;
    return true;
}

int nvm_writeNxdnTable(const void *buf, size_t len)
{
    struct nxdnHeader h;
    if (len > NXDN_BANK_SIZE - sizeof(h))
        return -1;
    if (!nxdnScanned) {
        /* Which bank is current: read into nowhere useful first */
        static uint8_t scratch[512];
        if (len <= sizeof(scratch))
            nvm_readNxdnTable(scratch, len);
    }
    uint8_t bank = (nxdnBank == 0) ? 1 : 0;
    uint32_t base = NXDN_BANK0 + (uint32_t)bank * NXDN_BANK_SIZE;
    h.magic = NXDN_MAGIC;
    h.seq = nxdnSeq + 1;
    h.len = (uint32_t)len;
    h.crc = chlist_crc32(buf, len);
    if (nvm_devErase(&eflash, base, NXDN_BANK_SIZE) < 0)
        return -1;
    if (nvm_devWrite(&eflash, base + sizeof(h), buf, len) < 0)
        return -1;
    if (nvm_devWrite(&eflash, base, &h, sizeof(h)) < 0)
        return -1;
    nxdnSeq = h.seq;
    nxdnBank = (int8_t)bank;
    return 0;
}
#endif /* CONFIG_NXDN_RX */


