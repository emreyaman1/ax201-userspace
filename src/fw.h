/* Parser for Intel "TLV" firmware files: the sections the chip boots from. */
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FW_MAGIC             0x0a4c5749u
#define FW_HEADER_BYTES      88
#define FW_TLV_SEC_RT        19
#define FW_TLV_PHY_SKU       23
#define FW_TLV_API_FLAGS     29
#define FW_TLV_CAPABILITIES  30
#define FW_TLV_CMD_VERSIONS  48
#define FW_TLV_UMAC_DEBUG    54
#define FW_TLV_LMAC_DEBUG    55
#define FW_ADDR_CACHE_BITS   0xc0000000u
#define FW_FLAG_WORDS        8
#define FW_SEPARATOR_CPU     0xFFFFCCCCu  /* between LMAC and UMAC */
#define FW_SEPARATOR_PAGING  0xAAAABBBBu  /* before the paging sections */
#define FW_MAX_SECTIONS      64

typedef struct {
    ULONG load_address;  /* address inside the chip */
    const UCHAR *data;
    ULONG length;
} FW_SECTION;

typedef struct {
    UCHAR *raw;
    char version[65];
    FW_SECTION section[FW_MAX_SECTIONS];
    int count;
    ULONG phy_config;    /* radio type, step, dash and antennas */
    ULONG api[FW_FLAG_WORDS], capability[FW_FLAG_WORDS];
    const UCHAR *versions;   /* entries: command, group, two version bytes */
    int version_count;
    ULONG lmac_error_table, umac_error_table;   /* where the chip logs a crash */
    /* The sections come in this order, with a separator between groups. */
    int lmac_count, umac_count, paging_count;
} FW_IMAGE;

static ULONG FwLe32(const UCHAR *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((ULONG)p[3] << 24);
}

static int FwGroupSize(const FW_IMAGE *fw, int start)
{
    int n = 0;

    while (start + n < fw->count &&
           fw->section[start + n].load_address != FW_SEPARATOR_CPU &&
           fw->section[start + n].load_address != FW_SEPARATOR_PAGING) {
        n++;
    }
    return n;
}

static __inline int FwHasApi(const FW_IMAGE *fw, int bit)
{
    return (fw->api[bit / 32] >> (bit % 32)) & 1;
}

static __inline int FwHasCapability(const FW_IMAGE *fw, int bit)
{
    return (fw->capability[bit / 32] >> (bit % 32)) & 1;
}

/* The version of a command this firmware speaks, or -1 if it does not say. */
static __inline int FwCommandVersion(const FW_IMAGE *fw, int group,
                                     int command)
{
    int i;

    for (i = 0; i < fw->version_count; i++) {
        if (fw->versions[4 * i] == command &&
            fw->versions[4 * i + 1] == group) {
            return fw->versions[4 * i + 2];
        }
    }
    return -1;
}

/* The version of the notification a command answers with, or -1. */
static __inline int FwNotificationVersion(const FW_IMAGE *fw, int group,
                                          int command)
{
    int i;

    for (i = 0; i < fw->version_count; i++) {
        if (fw->versions[4 * i] == command &&
            fw->versions[4 * i + 1] == group) {
            return fw->versions[4 * i + 3];
        }
    }
    return -1;
}

/* Returns NULL on success, otherwise what is wrong with the file. */
static const char *FwLoad(const char *path, FW_IMAGE *fw)
{
    FILE *file = NULL;
    long size;
    size_t at;

    memset(fw, 0, sizeof(*fw));
    if (fopen_s(&file, path, "rb") != 0 || file == NULL) {
        return "cannot open the file";
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size < FW_HEADER_BYTES || size > 16 * 1024 * 1024) {
        fclose(file);
        return "implausible file size";
    }
    fw->raw = (UCHAR *)malloc((size_t)size);
    if (fw->raw == NULL || fread(fw->raw, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        return "cannot read the file";
    }
    fclose(file);

    if (FwLe32(fw->raw) != 0 || FwLe32(fw->raw + 4) != FW_MAGIC) {
        return "not an Intel TLV firmware file";
    }
    memcpy(fw->version, fw->raw + 8, 64);

    at = FW_HEADER_BYTES;
    while ((size_t)size - at >= 8) {
        ULONG type = FwLe32(fw->raw + at);
        ULONG length = FwLe32(fw->raw + at + 4);
        size_t padded;

        at += 8;
        if (length > (size_t)size - at) {
            return "a record runs past the end of the file";
        }
        if (type == FW_TLV_SEC_RT) {
            FW_SECTION *s;

            if (length < 4 || fw->count >= FW_MAX_SECTIONS) {
                return "bad or too many firmware sections";
            }
            s = &fw->section[fw->count++];
            s->load_address = FwLe32(fw->raw + at);
            s->data = fw->raw + at + 4;
            s->length = length - 4;
        } else if (type == FW_TLV_PHY_SKU && length == 4) {
            fw->phy_config = FwLe32(fw->raw + at);
        } else if ((type == FW_TLV_API_FLAGS || type == FW_TLV_CAPABILITIES) &&
                   length == 8) {
            ULONG word = FwLe32(fw->raw + at);

            if (word < FW_FLAG_WORDS) {
                ULONG *flags = type == FW_TLV_API_FLAGS ? fw->api
                                                        : fw->capability;

                flags[word] |= FwLe32(fw->raw + at + 4);
            }
        } else if (type == FW_TLV_LMAC_DEBUG && length >= 4) {
            fw->lmac_error_table = FwLe32(fw->raw + at) & ~FW_ADDR_CACHE_BITS;
        } else if (type == FW_TLV_UMAC_DEBUG && length >= 4) {
            fw->umac_error_table = FwLe32(fw->raw + at) & ~FW_ADDR_CACHE_BITS;
        } else if (type == FW_TLV_CMD_VERSIONS) {
            fw->versions = fw->raw + at;
            fw->version_count = (int)(length / 4);
        }
        padded = ((size_t)length + 3) & ~(size_t)3;
        if (padded > (size_t)size - at) {
            break;
        }
        at += padded;
    }

    fw->lmac_count = FwGroupSize(fw, 0);
    fw->umac_count = FwGroupSize(fw, fw->lmac_count + 1);
    fw->paging_count = FwGroupSize(fw, fw->lmac_count + fw->umac_count + 2);
    if (fw->lmac_count == 0 || fw->umac_count == 0) {
        return "LMAC or UMAC sections are missing";
    }
    return NULL;
}
