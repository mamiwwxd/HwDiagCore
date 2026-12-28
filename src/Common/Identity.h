#pragma once

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#endif

// Deterministic SplitMix64-based PRNG seeded from 128-bit master seed + domain tag.
// Pure C, usable in both kernel-mode (at any IRQL) and user-mode.

typedef struct _HWDIAG_SEED {
    UINT64 Lo;
    UINT64 Hi;
} HWDIAG_SEED;

static __inline UINT64 HwDiagMix64(UINT64 x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

static __inline UINT64 HwDiagDeriveU64(HWDIAG_SEED seed, UINT64 domainTag, UINT64 index) {
    UINT64 h = seed.Lo ^ HwDiagMix64(seed.Hi ^ domainTag);
    return HwDiagMix64(h ^ HwDiagMix64(index));
}

// Plausible non-zero 32-bit volume serial avoiding sentinel patterns (e.g. 0xDEADBEEF)
static __inline UINT32 HwDiagDeriveVolumeSerial(HWDIAG_SEED seed, UINT32 volumeIndex) {
    UINT64 v = HwDiagDeriveU64(seed, 0x564F4C534552ULL /* 'VOLSER' */, volumeIndex);
    UINT32 s = (UINT32)(v & 0xFFFFFFFFu);
    if (s == 0 || s == 0xFFFFFFFFu || s == 0xDEADBEEFu || s == 0xCAFEBABEu || s == 0x12345678u) {
        s ^= 0x5A3C9617u;
        if (s == 0) s = 0x4C81A2E3u;
    }
    return s;
}

typedef enum _HWDIAG_VENDOR_KIND {
    HwVendorGeneric = 0,
    HwVendorWdc,
    HwVendorSeagate,
    HwVendorSamsung,
    HwVendorMicron,
    HwVendorKingston,
    HwVendorIntel,
    HwVendorNvmeGeneric
} HWDIAG_VENDOR_KIND;

static __inline HWDIAG_VENDOR_KIND HwDiagDetectVendor(const char* modelOrVendor) {
    if (!modelOrVendor) return HwVendorGeneric;
    // Simple case-insensitive substring check without CRT locale dependencies
    for (size_t i = 0; modelOrVendor[i] != '\0'; ++i) {
        char c0 = modelOrVendor[i];
        char u0 = (c0 >= 'a' && c0 <= 'z') ? (char)(c0 - 32) : c0;
        if (u0 == 'W' && (modelOrVendor[i + 1] == 'D' || modelOrVendor[i + 1] == 'd')) return HwVendorWdc;
        if (u0 == 'S' && (modelOrVendor[i + 1] == 'T' || modelOrVendor[i + 1] == 't')) return HwVendorSeagate;
        if (u0 == 'S' && (modelOrVendor[i + 1] == 'A' || modelOrVendor[i + 1] == 'a') &&
            (modelOrVendor[i + 2] == 'M' || modelOrVendor[i + 2] == 'm')) return HwVendorSamsung;
        if (u0 == 'M' && (modelOrVendor[i + 1] == 'I' || modelOrVendor[i + 1] == 'i') &&
            (modelOrVendor[i + 2] == 'C' || modelOrVendor[i + 2] == 'c')) return HwVendorMicron;
        if (u0 == 'K' && (modelOrVendor[i + 1] == 'I' || modelOrVendor[i + 1] == 'i') &&
            (modelOrVendor[i + 2] == 'N' || modelOrVendor[i + 2] == 'n')) return HwVendorKingston;
        if (u0 == 'I' && (modelOrVendor[i + 1] == 'N' || modelOrVendor[i + 1] == 'n') &&
            (modelOrVendor[i + 2] == 'T' || modelOrVendor[i + 2] == 't')) return HwVendorIntel;
        if (u0 == 'N' && (modelOrVendor[i + 1] == 'V' || modelOrVendor[i + 1] == 'v') &&
            (modelOrVendor[i + 2] == 'M' || modelOrVendor[i + 2] == 'm')) return HwVendorNvmeGeneric;
    }
    return HwVendorGeneric;
}

// Generate vendor-accurate ASCII serial into outBuf (null-terminated, maxLen includes NUL).
// Returns length excluding NUL.
static __inline size_t HwDiagFormatDiskSerial(
    HWDIAG_SEED seed,
    UINT32 diskIndex,
    HWDIAG_VENDOR_KIND vendor,
    char* outBuf,
    size_t maxLen
) {
    static const char kHex[] = "0123456789ABCDEF";
    static const char kAlnum[] = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    static const char kDigits[] = "0123456789";

    if (!outBuf || maxLen < 2) return 0;

    UINT64 r0 = HwDiagDeriveU64(seed, 0x4449534B534552ULL /* 'DISKSER' */, diskIndex);
    UINT64 r1 = HwDiagDeriveU64(seed, 0x4449534B53455232ULL, diskIndex);

    size_t targetLen = 16;
    const char* prefix = "";
    const char* charset = kAlnum;
    size_t charsetLen = sizeof(kAlnum) - 1;

    switch (vendor) {
    case HwVendorWdc:
        // WDC SATA/AHCI style: WD-WCC... (15 chars)
        prefix = "WD-WCC";
        targetLen = 15;
        charset = kAlnum;
        charsetLen = sizeof(kAlnum) - 1;
        break;
    case HwVendorSeagate:
        // Seagate 8-char alphanumeric
        targetLen = 8;
        charset = kAlnum;
        charsetLen = sizeof(kAlnum) - 1;
        break;
    case HwVendorSamsung:
        // Samsung NVMe/SSD 15-char alnum: S4...
        prefix = "S4";
        targetLen = 15;
        charset = kAlnum;
        charsetLen = sizeof(kAlnum) - 1;
        break;
    case HwVendorMicron:
        // Micron/Crucial 12-digit numeric
        targetLen = 12;
        charset = kDigits;
        charsetLen = sizeof(kDigits) - 1;
        break;
    case HwVendorKingston:
        // Kingston 16-char hex
        prefix = "50026B7";
        targetLen = 16;
        charset = kHex;
        charsetLen = sizeof(kHex) - 1;
        break;
    case HwVendorIntel:
        prefix = "BT";
        targetLen = 16;
        charset = kAlnum;
        charsetLen = sizeof(kAlnum) - 1;
        break;
    case HwVendorNvmeGeneric:
        // NVMe EUI-64 / 16-char hex
        targetLen = 16;
        charset = kHex;
        charsetLen = sizeof(kHex) - 1;
        break;
    case HwVendorGeneric:
    default:
        targetLen = 16;
        charset = kHex;
        charsetLen = sizeof(kHex) - 1;
        break;
    }

    if (targetLen >= maxLen) {
        targetLen = maxLen - 1;
    }

    size_t pos = 0;
    while (prefix[pos] != '\0' && pos < targetLen) {
        outBuf[pos] = prefix[pos];
        ++pos;
    }

    UINT64 state = r0 ^ r1;
    while (pos < targetLen) {
        state = HwDiagMix64(state + pos);
        outBuf[pos++] = charset[state % charsetLen];
    }
    outBuf[pos] = '\0';
    return pos;
}

// Generate 6-byte MAC preserving original OUI (first 3 bytes), setting locally-administered
// bit (0x02) and clearing multicast bit (0x01) on byte 0.
static __inline void HwDiagDeriveMac(HWDIAG_SEED seed, UINT32 nicIndex, const UINT8 origMac[6], UINT8 outMac[6]) {
    UINT64 r = HwDiagDeriveU64(seed, 0x4D414341444452ULL /* 'MACADDR' */, nicIndex);
    outMac[0] = (UINT8)((origMac[0] & 0xFCu) | 0x02u);
    outMac[1] = origMac[1];
    outMac[2] = origMac[2];
    outMac[3] = (UINT8)((r >> 16) & 0xFFu);
    outMac[4] = (UINT8)((r >> 8) & 0xFFu);
    outMac[5] = (UINT8)(r & 0xFFu);
}
