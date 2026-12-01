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
    ULONG phy_config;    /* radio type, step and dash */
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
