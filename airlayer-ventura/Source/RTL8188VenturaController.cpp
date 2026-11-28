/*
 * RTL8188VenturaController.cpp — Classic IO80211Controller driver for macOS 13 Ventura
 *
 * Bridges macOS 13.x Ventura (Darwin 22) IO80211Family (IO80211Controller +
 * IO80211Interface) to RTWUSBController via RTLRadioABI.h (ABI-2,
 * callPlatformFunction).
 *
 * Activation gate:
 *   - Running kernel must be Darwin 22 (version_major == 22, macOS 13 Ventura)
 *   - Boot-arg rtlair >= 2 must be set (e.g. rtlair=2)
 *   - Provider RTWUSBController must answer rtlRadioAbi == RTL_RADIO_ABI (2)
 *
 * AWDL note:
 *   When boot-arg rtlawdl=1 is set, this driver attaches a passive Channel-6
 *   monitor/diagnostic hook (rtlRadioAwdlHook) and publishes RTLAwdlVenturaDiag
 *   in IORegistry. Full software AWDL (awdl0) on macOS 13 Ventura requires
 *   IO80211P2PInterface vtable matching, which is not implemented here; use
 *   macOS 14/15/26 Skywalk RTL88AirLayer.kext for full awdl0 support.
 *
 * Copyright (c) 2026 DrogaBox / RTL8188EUS-Native-macOS — GPL-2.0
 */
#include "RTL8188VenturaController.hpp"
#include <libkern/version.h>
#include <libkern/OSAtomic.h>
#include <libkern/OSByteOrder.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>

#define super IO80211Controller
OSDefineMetaClassAndStructors(RTL8188VenturaController, IO80211Controller)

#define kVenturaLogProp  "RTLAirVenturaLog"
#define kVenturaLogMax   120
#define kAwdlDiagProp    "RTLAwdlVenturaDiag"
#define kFpProp          "RTLAirVenturaFingerprint"

#define ERR_NOT_ASSOCIATED ((SInt32)6) /* ENXIO, matches classic IO80211 drivers */

#ifndef APPLE80211_IOC_ASSOCIATION_STATUS
#define APPLE80211_IOC_ASSOCIATION_STATUS 50
#endif
#ifndef APPLE80211_STATUS_SUCCESS
#define APPLE80211_STATUS_SUCCESS 0
#endif
#ifndef APPLE80211_STATUS_UNAVAILABLE
#define APPLE80211_STATUS_UNAVAILABLE 0xffff
#endif
#ifndef APPLE80211_RESULT_UNAVAILABLE
#if !defined(RTL_USING_MACKERNELSDK_80211) || !RTL_USING_MACKERNELSDK_80211
#define APPLE80211_RESULT_UNAVAILABLE 0
#endif
#endif

namespace {

struct rtl_ventura_assoc_status_data {
    uint32_t version;
    uint32_t status;
};

struct rtl_ventura_rsn_ie_data {
    uint32_t version;
    uint16_t len;
    uint8_t  ie[APPLE80211_MAX_RSN_IE_LEN];
};

struct rtl_ventura_deauth_data {
    uint32_t          version;
    uint32_t          deauth_reason;
    struct ether_addr deauth_ea;
};

uint64_t uptimeMs()
{
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

uint32_t chanFlags(uint8_t band, uint8_t bw)
{
    uint32_t f = (band == RTL_RADIO_BAND_5G) ? APPLE80211_C_FLAG_5GHZ : APPLE80211_C_FLAG_2GHZ;
    if (bw == RTL_RADIO_BW_80)
        f |= APPLE80211_C_FLAG_80MHZ;
    else if (bw == RTL_RADIO_BW_40)
        f |= APPLE80211_C_FLAG_40MHZ;
    else
        f |= APPLE80211_C_FLAG_20MHZ;
    return f;
}

uint32_t descRateMbps(uint8_t rate, uint8_t bw, uint8_t sgi)
{
    static const uint16_t legacy[12] = { 10, 20, 55, 110, 60, 90, 120, 180, 240, 360, 480, 540 };
    static const uint16_t vht[3][10] = {
        {  65, 130, 195, 260,  390,  520,  585,  650,  780,  867 },
        { 135, 270, 405, 540,  810, 1080, 1215, 1350, 1620, 1800 },
        { 293, 585, 878, 1170, 1755, 2340, 2633, 2925, 3510, 3900 },
    };
    if (rate < 12)
        return legacy[rate] / 10;
    if (bw > RTL_RADIO_BW_80)
        bw = RTL_RADIO_BW_20;
    uint32_t x10;
    if (rate < 0x2C) {
        uint8_t mcs = (uint8_t)(rate - 0x0C);
        x10 = vht[bw][mcs % 8] * (mcs / 8 + 1);
    } else {
        uint8_t idx = (uint8_t)(rate - 0x2C);
        x10 = vht[bw][idx % 10] * (idx / 10 + 1);
    }
    if (sgi)
        x10 = x10 * 10 / 9;
    return (x10 + 5) / 10;
}

/* ---- PBKDF2-SHA1 (RFC 2898 / IEEE 802.11i) for WPA2-PSK passphrase -> PMK ---- */
struct RtlSha1Ctx {
    uint32_t state[5];
    uint64_t count;
    uint8_t  buffer[64];
};

inline uint32_t rtlRol32(uint32_t val, int bits)
{
    return (val << bits) | (val >> (32 - bits));
}

void rtlSha1Transform(uint32_t state[5], const uint8_t buffer[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)buffer[i * 4 + 0] << 24) |
               ((uint32_t)buffer[i * 4 + 1] << 16) |
               ((uint32_t)buffer[i * 4 + 2] << 8)  |
               ((uint32_t)buffer[i * 4 + 3]);
    }
    for (int i = 16; i < 80; i++)
        w[i] = rtlRol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d);       k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                  k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                  k = 0xCA62C1D6; }
        uint32_t temp = rtlRol32(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rtlRol32(b, 30); b = a; a = temp;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
}

void rtlSha1Init(RtlSha1Ctx *ctx)
{
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xEFCDAB89;
    ctx->state[2] = 0x98BADCFE;
    ctx->state[3] = 0x10325476;
    ctx->state[4] = 0xC3D2E1F0;
    ctx->count = 0;
}

void rtlSha1Update(RtlSha1Ctx *ctx, const uint8_t *data, size_t len)
{
    size_t idx = (size_t)(ctx->count & 0x3F);
    ctx->count += len;
    if (idx) {
        size_t left = 64 - idx;
        if (len < left) {
            memcpy(ctx->buffer + idx, data, len);
            return;
        }
        memcpy(ctx->buffer + idx, data, left);
        rtlSha1Transform(ctx->state, ctx->buffer);
        data += left;
        len -= left;
    }
    while (len >= 64) {
        rtlSha1Transform(ctx->state, data);
        data += 64;
        len -= 64;
    }
    if (len)
        memcpy(ctx->buffer, data, len);
}

void rtlSha1Final(RtlSha1Ctx *ctx, uint8_t digest[20])
{
    uint64_t bits = ctx->count * 8;
    uint8_t pad = 0x80, zero = 0x00, len_be[8];
    for (int i = 0; i < 8; i++)
        len_be[7 - i] = (uint8_t)(bits >> (i * 8));
    rtlSha1Update(ctx, &pad, 1);
    while ((ctx->count & 0x3F) != 56)
        rtlSha1Update(ctx, &zero, 1);
    rtlSha1Update(ctx, len_be, 8);
    for (int i = 0; i < 5; i++) {
        digest[i * 4 + 0] = (uint8_t)(ctx->state[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)(ctx->state[i]);
    }
    volatile uint8_t *zp = (volatile uint8_t *)ctx;
    for (size_t i = 0; i < sizeof(*ctx); i++)
        zp[i] = 0;
}

void rtlHmacSha1(const uint8_t *key, size_t keyLen,
                 const uint8_t *data, size_t dataLen, uint8_t mac[20])
{
    RtlSha1Ctx ctx;
    uint8_t kIpad[64], kOpad[64], tk[20], inner[20];
    memset(tk, 0, sizeof(tk));
    if (keyLen > 64) {
        rtlSha1Init(&ctx);
        rtlSha1Update(&ctx, key, keyLen);
        rtlSha1Final(&ctx, tk);
        key = tk;
        keyLen = 20;
    }
    memset(kIpad, 0x36, 64);
    memset(kOpad, 0x5c, 64);
    for (size_t i = 0; i < keyLen; i++) {
        kIpad[i] ^= key[i];
        kOpad[i] ^= key[i];
    }
    rtlSha1Init(&ctx);
    rtlSha1Update(&ctx, kIpad, 64);
    rtlSha1Update(&ctx, data, dataLen);
    rtlSha1Final(&ctx, inner);
    rtlSha1Init(&ctx);
    rtlSha1Update(&ctx, kOpad, 64);
    rtlSha1Update(&ctx, inner, 20);
    rtlSha1Final(&ctx, mac);
    memset(kIpad, 0, sizeof(kIpad));
    memset(kOpad, 0, sizeof(kOpad));
    memset(tk, 0, sizeof(tk));
    memset(inner, 0, sizeof(inner));
}

void rtlPbkdf2Sha1(const uint8_t *passphrase, size_t passLen,
                   const uint8_t *ssid, size_t ssidLen, uint8_t pmk[32])
{
    uint8_t saltBlk[40], u[20], t[20];
    if (ssidLen > 32)
        ssidLen = 32;
    for (uint32_t blk = 1; blk <= 2; blk++) {
        memcpy(saltBlk, ssid, ssidLen);
        saltBlk[ssidLen + 0] = 0;
        saltBlk[ssidLen + 1] = 0;
        saltBlk[ssidLen + 2] = 0;
        saltBlk[ssidLen + 3] = (uint8_t)blk;
        rtlHmacSha1(passphrase, passLen, saltBlk, ssidLen + 4, u);
        memcpy(t, u, 20);
        for (int iter = 1; iter < 4096; iter++) {
            rtlHmacSha1(passphrase, passLen, u, 20, u);
            for (int j = 0; j < 20; j++)
                t[j] ^= u[j];
        }
        if (blk == 1)
            memcpy(pmk, t, 20);
        else
            memcpy(pmk + 20, t, 12);
    }
    memset(saltBlk, 0, sizeof(saltBlk));
    memset(u, 0, sizeof(u));
    memset(t, 0, sizeof(t));
}

/* SFINAE helpers so slight MacKernelSDK field variations compile cleanly. */
template <typename T>
auto setRateSlot(T &slot, uint32_t mbps, uint32_t flags, int)
    -> decltype((void)slot.rate, void())
{
    slot.version = APPLE80211_VERSION;
    slot.rate = mbps;
    slot.flags = flags;
}

template <typename T>
void setRateSlot(T &slot, uint32_t mbps, uint32_t, long)
{
    slot = (T)mbps;
}

template <typename T>
auto setMcsIndex(T *md, uint32_t idx, int)
    -> decltype((void)md->index, void())
{
    md->index = idx;
}

template <typename T>
void setMcsIndex(T *md, uint32_t idx, long)
{
    if (sizeof(*md) >= 8)
        *(uint32_t *)((uint8_t *)md + 4) = idx;
}

template <typename T>
auto setLinkDownField(T *ed, bool down, int)
    -> decltype((void)ed->isLinkDown, void())
{
    ed->isLinkDown = down;
}

template <typename T>
void setLinkDownField(T *, bool, long)
{
}

template <typename T>
auto callSetLinkState(T *iface, IO80211LinkState st, int)
    -> decltype((void)iface->setLinkState(st, 0u), void())
{
    iface->setLinkState(st, 0u);
}

template <typename T>
void callSetLinkState(T *, IO80211LinkState, long)
{
}

template <typename T>
auto getAssocRsnIe(const T *ad, uint8_t *dst, uint32_t maxLen, uint32_t *outLen, int)
    -> decltype((void)ad->ad_rsn_ie_len, (void)ad->ad_rsn_ie[0], void())
{
    uint32_t n = ad->ad_rsn_ie_len;
    if (n > maxLen)
        n = maxLen;
    if (n > 0)
        memcpy(dst, ad->ad_rsn_ie, n);
    *outLen = n;
}

template <typename T>
void getAssocRsnIe(const T *ad, uint8_t *dst, uint32_t maxLen, uint32_t *outLen, long)
{
    uint32_t n = 0;
    if ((ad->ad_rsn_ie[0] == 48 || ad->ad_rsn_ie[0] == 221) && ad->ad_rsn_ie[1] > 0) {
        n = 2u + (uint32_t)ad->ad_rsn_ie[1];
        if (n > maxLen)
            n = maxLen;
        memcpy(dst, ad->ad_rsn_ie, n);
    }
    *outLen = n;
}

bool ieExtractCountry(const struct rtl_radio_bss *b, char cc[2])
{
    uint32_t n = (b->ies_len > RTL_RADIO_MAX_IES) ? RTL_RADIO_MAX_IES : b->ies_len;
    for (uint32_t o = 0; o + 2 <= n; ) {
        uint8_t id = b->ies[o];
        uint8_t len = b->ies[o + 1];
        if (o + 2 + len > n)
            break;
        if (id == 7 && len >= 2 &&
            b->ies[o + 2] >= 'A' && b->ies[o + 2] <= 'Z' &&
            b->ies[o + 3] >= 'A' && b->ies[o + 3] <= 'Z') {
            cc[0] = (char)b->ies[o + 2];
            cc[1] = (char)b->ies[o + 3];
            return true;
        }
        o += (uint32_t)(2 + len);
    }
    return false;
}

} /* namespace */

/* =========================================================================
 * Logging & IORegistry Diagnostics
 * ========================================================================= */
void RTL8188VenturaController::logMsg(const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    IOLog("RTL8188AirLayerVentura: %s\n", buf);
    IOService *target = _radio ? _radio : (IOService *)this;
    OSString *line = OSString::withCString(buf);
    if (!target || !line) {
        OSSafeReleaseNULL(line);
        return;
    }
    OSArray *old = OSDynamicCast(OSArray, target->getProperty(kVenturaLogProp));
    OSArray *arr = old ? OSArray::withArray(old, kVenturaLogMax + 1) : OSArray::withCapacity(16);
    if (arr) {
        while (arr->getCount() >= kVenturaLogMax)
            arr->removeObject(0);
        arr->setObject(line);
        target->setProperty(kVenturaLogProp, arr);
        arr->release();
    }
    line->release();
}

void RTL8188VenturaController::publishFingerprint()
{
    static const char *const kClasses[] = {
        "IO80211Controller",
        "IO80211Interface",
        "IO80211WorkLoop",
        "IO80211P2PInterface"
    };
    OSDictionary *fp = OSDictionary::withCapacity(10);
    if (!fp)
        return;
    OSNumber *darwin = OSNumber::withNumber((uint64_t)version_major, 32);
    if (darwin) {
        fp->setObject("darwinMajor", darwin);
        darwin->release();
    }
    for (const char *cls : kClasses) {
        const OSSymbol *sym = OSSymbol::withCString(cls);
        const OSMetaClass *mc = sym ? OSMetaClass::getMetaClassWithName(sym) : nullptr;
        OSSafeReleaseNULL(sym);
        uint32_t sz = mc ? (uint32_t)mc->getClassSize() : 0;
        OSNumber *num = OSNumber::withNumber((uint64_t)sz, 32);
        if (num) {
            fp->setObject(cls, num);
            num->release();
        }
        if (mc && mc->getSuperClass() && mc->getSuperClass()->getClassName()) {
            char key[64];
            snprintf(key, sizeof(key), "%s.super", cls);
            OSString *sup = OSString::withCString(mc->getSuperClass()->getClassName());
            if (sup) {
                fp->setObject(key, sup);
                sup->release();
            }
        }
    }
    setProperty(kFpProp, fp);
    if (_radio)
        _radio->setProperty(kFpProp, fp);
    fp->release();
}

/* =========================================================================
 * Lifecycle: start / stop / free
 * ========================================================================= */
bool RTL8188VenturaController::start(IOService *provider)
{
    if (!provider)
        return false;

    _radio = provider;
    _radio->retain();
    publishFingerprint();

    if (version_major != 22) {
        logMsg("inactive: Darwin major %d != 22 (macOS 13 Ventura required)", version_major);
        OSSafeReleaseNULL(_radio);
        return false;
    }

    uint32_t armed = 0;
    if (!PE_parse_boot_argn("rtlair", &armed, sizeof(armed)) || armed < 2) {
        logMsg("inactive: boot-arg rtlair=%u (need rtlair=2 on Ventura)", armed);
        OSSafeReleaseNULL(_radio);
        return false;
    }
    _armed = armed;

    uint32_t awdl = 0;
    PE_parse_boot_argn("rtlawdl", &awdl, sizeof(awdl));
    _awdlArmed = (awdl != 0);

    uint32_t abi = 0;
    if (radio(RTL_RADIO_FN_ABI, &abi) != kIOReturnSuccess || abi != RTL_RADIO_ABI) {
        logMsg("radio ABI %u incompatible (need %u)", abi, RTL_RADIO_ABI);
        OSSafeReleaseNULL(_radio);
        return false;
    }

    static const uint8_t kZeroMac[6] = {};
    if (radio(RTL_RADIO_FN_MAC, _mac) != kIOReturnSuccess || memcmp(_mac, kZeroMac, 6) == 0) {
        logMsg("radio has no valid MAC address");
        OSSafeReleaseNULL(_radio);
        return false;
    }

    _symTx = OSSymbol::withCString(RTL_RADIO_FN_TX);
    _symTx80211 = OSSymbol::withCString(RTL_RADIO_FN_TX_80211);
    _lock = IOLockAlloc();
    _rxLock = IOLockAlloc();
    _awdlDiagLock = IOLockAlloc();
    _pollCall = thread_call_allocate(&RTL8188VenturaController::pollEntry, this);
    _rxDrainCall = thread_call_allocate(&RTL8188VenturaController::rxDrainEntry, this);
    _awdlDiagCall = thread_call_allocate(&RTL8188VenturaController::awdlDiagEntry, this);
    _scanBss = (struct rtl_radio_bss *)IOMallocZero(sizeof(*_scanBss) * kScanMax);
    _scanResults = (struct rtl_ventura_scan_result *)IOMallocZero(sizeof(*_scanResults) * kScanMax);

    if (!_symTx || !_symTx80211 || !_lock || !_rxLock || !_awdlDiagLock ||
        !_pollCall || !_rxDrainCall || !_awdlDiagCall ||
        !_scanBss || !_scanResults) {
        logMsg("resource allocation failed");
        OSSafeReleaseNULL(_radio);
        return false;
    }

    _power = 1;
    _authLower = APPLE80211_AUTHTYPE_OPEN;
    _authUpper = APPLE80211_AUTHTYPE_NONE;
    _countryCode[0] = 'U';
    _countryCode[1] = 'S';
    _countryCode[2] = '\0';

    if (!super::start(provider)) {
        logMsg("IO80211Controller::start failed");
        OSSafeReleaseNULL(_radio);
        return false;
    }

    publishMedia();

    if (!_netif)
        _netif = getNetworkInterface();
    if (!_netif) {
        if (!attachInterface((IONetworkInterface **)&_netif, true) || !_netif) {
            logMsg("attachInterface(IO80211Interface) failed");
            super::stop(provider);
            OSSafeReleaseNULL(_radio);
            return false;
        }
    }

    setProperty("IOMACAddress", _mac, sizeof(_mac));
    setupAwdlDiag();
    registerService();
    logMsg("started (rtlair=%u, rtlawdl=%u, mac=%02x:%02x:%02x:%02x:%02x:%02x)",
           _armed, _awdlArmed ? 1u : 0u,
           _mac[0], _mac[1], _mac[2], _mac[3], _mac[4], _mac[5]);
    return true;
}

void RTL8188VenturaController::stop(IOService *provider)
{
    _stopping = true;
    teardownAwdlDiag();
    setDataPath(false);
    if (_phase != kIdle)
        radio(RTL_RADIO_FN_LEAVE);

    if (_pollCall) {
        thread_call_cancel_wait(_pollCall);
        thread_call_cancel_wait(_pollCall);
    }
    if (_rxDrainCall)
        thread_call_cancel_wait(_rxDrainCall);
    if (_awdlDiagCall)
        thread_call_cancel_wait(_awdlDiagCall);
    flushRx();

    if (_netif) {
        detachInterface(_netif, true);
        _netif = nullptr;
    }
    super::stop(provider);
    OSSafeReleaseNULL(_radio);
}

void RTL8188VenturaController::free()
{
    if (_pollCall) {
        thread_call_free(_pollCall);
        _pollCall = nullptr;
    }
    if (_rxDrainCall) {
        thread_call_free(_rxDrainCall);
        _rxDrainCall = nullptr;
    }
    if (_awdlDiagCall) {
        thread_call_free(_awdlDiagCall);
        _awdlDiagCall = nullptr;
    }
    if (_scanBss) {
        IOFree(_scanBss, sizeof(*_scanBss) * kScanMax);
        _scanBss = nullptr;
    }
    if (_scanResults) {
        IOFree(_scanResults, sizeof(*_scanResults) * kScanMax);
        _scanResults = nullptr;
    }
    if (_lock) {
        IOLockFree(_lock);
        _lock = nullptr;
    }
    if (_rxLock) {
        IOLockFree(_rxLock);
        _rxLock = nullptr;
    }
    if (_awdlDiagLock) {
        IOLockFree(_awdlDiagLock);
        _awdlDiagLock = nullptr;
    }
    OSSafeReleaseNULL(_medium);
    OSSafeReleaseNULL(_mediumDict);
    OSSafeReleaseNULL(_symTx);
    OSSafeReleaseNULL(_symTx80211);
    OSSafeReleaseNULL(_radio);
    super::free();
}

/* =========================================================================
 * IONetworkController / IOEthernetController Overrides
 * ========================================================================= */
bool RTL8188VenturaController::publishMedia()
{
    _mediumDict = OSDictionary::withCapacity(2);
    if (!_mediumDict)
        return false;
    _medium = IONetworkMedium::medium(kIOMediumIEEE80211Auto, 0);
    if (!_medium)
        return false;
    IONetworkMedium::addMedium(_mediumDict, _medium);
    bool ok = publishMediumDictionary(_mediumDict);
    if (ok)
        setCurrentMedium(_medium);
    return ok;
}

IOOutputQueue *RTL8188VenturaController::createOutputQueue()
{
    IOWorkLoop *wl = getWorkLoop();
    return wl ? IOGatedOutputQueue::withTarget(this, wl, kTxQueueCap) : nullptr;
}

bool RTL8188VenturaController::configureInterface(IONetworkInterface *netif)
{
    if (!super::configureInterface(netif))
        return false;
    IONetworkData *data = netif->getNetworkData(kIONetworkStatsKey);
    (void)data;
    return true;
}

IOReturn RTL8188VenturaController::enable(IONetworkInterface *netif)
{
    _enabled = true;
    _power = 1;
    if (_phase == kLinked)
        updateMediumLink(true, descRateMbps(_linkSt.tx_rate, _linkSt.bss_bw, _linkSt.tx_sgi));
    else
        updateMediumLink(false, 0);
    if (IOOutputQueue *q = getOutputQueue())
        q->start();
    if (netif == _netif)
        postInterfaceMessage(APPLE80211_M_POWER_CHANGED);
    return kIOReturnSuccess;
}

IOReturn RTL8188VenturaController::disable(IONetworkInterface *netif)
{
    _enabled = false;
    if (IOOutputQueue *q = getOutputQueue())
        q->stop();
    leave(true, true, 3, "disable");
    updateMediumLink(false, 0);
    (void)netif;
    return kIOReturnSuccess;
}

IOReturn RTL8188VenturaController::getHardwareAddress(IOEthernetAddress *addr)
{
    if (!addr)
        return kIOReturnBadArgument;
    memcpy(addr->bytes, _mac, sizeof(addr->bytes));
    return kIOReturnSuccess;
}

UInt32 RTL8188VenturaController::getFeatures() const
{
    return kIONetworkFeatureSoftwareVlan;
}

IOReturn RTL8188VenturaController::getPacketFilters(const OSSymbol *group, UInt32 *filters) const
{
    if (!filters)
        return kIOReturnBadArgument;
    if (group == gIONetworkFilterGroup) {
        *filters = kIOPacketFilterUnicast | kIOPacketFilterBroadcast |
                   kIOPacketFilterMulticast | kIOPacketFilterMulticastAll |
                   kIOPacketFilterPromiscuous;
        return kIOReturnSuccess;
    }
    return super::getPacketFilters(group, filters);
}

IOReturn RTL8188VenturaController::setMulticastMode(bool)
{
    return kIOReturnSuccess;
}

IOReturn RTL8188VenturaController::setMulticastList(IOEthernetAddress *, UInt32)
{
    return kIOReturnSuccess;
}

IOReturn RTL8188VenturaController::setPromiscuousMode(bool)
{
    return kIOReturnSuccess;
}

UInt32 RTL8188VenturaController::outputPacket(mbuf_t m, void *)
{
    if (!m)
        return kIOReturnOutputDropped;
    if (_stopping || !_dataHooked || !_radio || !_symTx) {
        mbuf_freem(m);
        return kIOReturnOutputDropped;
    }
    IOReturn r = _radio->callPlatformFunction(_symTx, false, m, nullptr, nullptr, nullptr);
    if (r == kIOReturnSuccess) {
        OSIncrementAtomic64(&_txPkts);
        return kIOReturnOutputSuccess;
    }
    /* RTWUSBController::radioTx frees m on every failure except kIOReturnBusy. */
    if (r == kIOReturnBusy)
        mbuf_freem(m);
    return kIOReturnOutputDropped;
}

/* =========================================================================
 * Radio ABI Helpers & RX/TX Data Bridge
 * ========================================================================= */
IOReturn RTL8188VenturaController::radio(const char *fn, void *p1, void *p2, void *p3)
{
    IOService *rad = _radio;
    if (!rad)
        return kIOReturnNotReady;
    const OSSymbol *sym = OSSymbol::withCString(fn);
    if (!sym)
        return kIOReturnNoMemory;
    IOReturn r = rad->callPlatformFunction(sym, false, p1, p2, p3, nullptr);
    sym->release();
    return r;
}

IOReturn RTL8188VenturaController::radioStatus(struct rtl_radio_status *st)
{
    bzero(st, sizeof(*st));
    return radio(RTL_RADIO_FN_STATUS, st);
}

IOReturn RTL8188VenturaController::linkStatus(struct rtl_radio_status *st)
{
    if (_phase != kLinked)
        return ERR_NOT_ASSOCIATED;
    IOReturn r = radioStatus(st);
    if (r != kIOReturnSuccess)
        return r;
    return (st->state == RTL_RADIO_S_LINKED) ? kIOReturnSuccess : ERR_NOT_ASSOCIATED;
}

IOReturn RTL8188VenturaController::radioTx80211(const uint8_t *frame, uint32_t *len)
{
    if (!_radio || !_symTx80211)
        return kIOReturnNotReady;
    return _radio->callPlatformFunction(_symTx80211, false, (void *)frame, len, nullptr, nullptr);
}

IOReturn RTL8188VenturaController::radioAwdlPort(const uint8_t *mac)
{
    return radio(RTL_RADIO_FN_AWDL_PORT, (void *)mac);
}

IOReturn RTL8188VenturaController::radioAwdlOffch(uint32_t channel)
{
    return radio(RTL_RADIO_FN_AWDL_OFFCH, &channel);
}

void RTL8188VenturaController::syncMac()
{
    uint8_t want[6], have[6];
    OSData *d = _netif ? OSDynamicCast(OSData, _netif->getProperty("IOMACAddress")) : nullptr;
    if (!d || d->getLength() != 6) {
        d = OSDynamicCast(OSData, getProperty("IOMACAddress"));
    }
    if (!d || d->getLength() != 6)
        return;
    memcpy(want, d->getBytesNoCopy(), 6);
    if (radio(RTL_RADIO_FN_MAC, have) == kIOReturnSuccess && memcmp(want, have, 6) == 0)
        return;
    IOReturn r = radio(RTL_RADIO_FN_SET_MAC, want);
    if (r == kIOReturnBusy) {
        radio(RTL_RADIO_FN_LEAVE);
        r = radio(RTL_RADIO_FN_SET_MAC, want);
    }
    if (r == kIOReturnSuccess)
        memcpy(_mac, want, 6);
    logMsg("syncMac -> %02x:%02x:%02x:%02x:%02x:%02x (0x%x)",
           want[0], want[1], want[2], want[3], want[4], want[5], r);
}

void RTL8188VenturaController::setDataPath(bool on)
{
    if (_armed < 2 || on == _dataHooked)
        return;
    _dataHooked = on;
    radio(RTL_RADIO_FN_DATA_HOOK,
          on ? (void *)&RTL8188VenturaController::rxHook : nullptr,
          on ? this : nullptr);
    logMsg("data path %s", on ? "attached" : "detached");
}

void RTL8188VenturaController::rxHook(void *ctx, void *mbuf)
{
    RTL8188VenturaController *me = (RTL8188VenturaController *)ctx;
    mbuf_t m = (mbuf_t)mbuf;
    if (!me || !m)
        return;

    bool kick = false;
    IOLockLock(me->_rxLock);
    if (me->_dataHooked && !me->_stopping && me->_rxCount < kRxQueueMax) {
        mbuf_setnextpkt(m, nullptr);
        if (me->_rxTail)
            mbuf_setnextpkt(me->_rxTail, m);
        else
            me->_rxHead = m;
        me->_rxTail = m;
        kick = (me->_rxCount++ == 0);
        m = nullptr;
    }
    IOLockUnlock(me->_rxLock);

    if (m)
        mbuf_freem(m);
    else if (kick && me->_rxDrainCall)
        thread_call_enter(me->_rxDrainCall);
}

void RTL8188VenturaController::rxDrainEntry(thread_call_param_t p0, thread_call_param_t)
{
    ((RTL8188VenturaController *)p0)->rxDrain();
}

void RTL8188VenturaController::rxDrain()
{
    IOLockLock(_rxLock);
    mbuf_t chain = _rxHead;
    _rxHead = _rxTail = nullptr;
    _rxCount = 0;
    IOLockUnlock(_rxLock);

    if (!chain)
        return;
    if (!_netif || !_dataHooked || _stopping) {
        mbuf_freem_list(chain);
        return;
    }
    uint32_t delivered = 0;
    while (chain) {
        mbuf_t m = chain;
        chain = mbuf_nextpkt(m);
        mbuf_setnextpkt(m, nullptr);
        _netif->inputPacket(m, 0, IONetworkInterface::kInputOptionQueuePacket);
        delivered++;
    }
    if (delivered) {
        _netif->flushInputQueue();
        OSAddAtomic64((SInt64)delivered, &_rxPkts);
    }
}

void RTL8188VenturaController::flushRx()
{
    if (!_rxLock)
        return;
    IOLockLock(_rxLock);
    mbuf_t chain = _rxHead;
    _rxHead = _rxTail = nullptr;
    _rxCount = 0;
    IOLockUnlock(_rxLock);
    if (chain)
        mbuf_freem_list(chain);
}

struct PostMsgArgs {
    IO80211Interface *iface;
    uint32_t msg;
    void *data;
    size_t len;
};

static IOReturn gatedPostMessage(OSObject *, void *arg, void *, void *, void *)
{
    PostMsgArgs *a = (PostMsgArgs *)arg;
    if (a->iface)
        a->iface->postMessage(a->msg, a->data, a->len);
    return kIOReturnSuccess;
}

void RTL8188VenturaController::postInterfaceMessage(uint32_t msg, void *data, size_t len)
{
    if (!_netif || _stopping)
        return;
    IOWorkLoop *wl = getWorkLoop();
    PostMsgArgs args = { _netif, msg, data, len };
    if (wl && !wl->inGate())
        wl->runAction(&gatedPostMessage, this, &args);
    else
        gatedPostMessage(this, &args, nullptr, nullptr, nullptr);
}

void RTL8188VenturaController::updateMediumLink(bool up, uint32_t rateMbps)
{
    UInt32 status = kIONetworkLinkValid;
    if (up)
        status |= kIONetworkLinkActive;
    setLinkStatus(status, _medium, (UInt64)rateMbps * 1000000ULL);
    if (_netif)
        callSetLinkState(_netif, up ? kIO80211NetworkLinkUp : kIO80211NetworkLinkDown, 0);
}

/* =========================================================================
 * Scan / Join / Link Monitor State Machine
 * ========================================================================= */
void RTL8188VenturaController::schedulePoll(uint32_t ms)
{
    if (_stopping || !_pollCall)
        return;
    uint64_t deadline = 0;
    clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
    thread_call_enter_delayed(_pollCall, deadline);
}

void RTL8188VenturaController::pollEntry(thread_call_param_t p0, thread_call_param_t)
{
    ((RTL8188VenturaController *)p0)->poll();
}

void RTL8188VenturaController::poll()
{
    if (_stopping)
        return;

    struct rtl_radio_status st;
    radioStatus(&st);

    IOLockLock(_lock);
    bool scan = _scanPending;
    bool serve = _scanServe;
    bool scanLinked = _scanLinked;
    Phase phase = _phase;
    uint32_t scanTicks = scan ? ++_scanTicks : 0;
    uint32_t joinTicks = (phase == kJoining) ? ++_joinTicks : 0;
    IOLockUnlock(_lock);

    uint32_t nextMs = 0;
    if (scan) {
        bool busy = !serve && (st.state == RTL_RADIO_S_SCAN || st.scanning ||
                               (scanLinked && scanTicks < 10));
        if (busy && scanTicks < 40)
            nextMs = 250;
        else
            finishScan();
    }

    if (phase == kJoining) {
        uint32_t trace = st.state | ((uint32_t)st.port_valid << 8) | ((uint32_t)st.scanning << 9);
        bool dropped = (_joinTrace & 0xFF) == RTL_RADIO_S_JOINING && st.state == RTL_RADIO_S_IDLE;
        if (trace != _joinTrace) {
            _joinTrace = trace;
            logMsg("join tick %u: state=%u port=%u scan=%u",
                   joinTicks, st.state, st.port_valid, st.scanning);
        }
        if (st.state == RTL_RADIO_S_LINKED && st.port_valid) {
            reportJoin(true, &st);
            if (!nextMs)
                nextMs = 1000;
        } else if (joinTicks >= 180) {
            reportJoin(false, &st);
        } else {
            if ((dropped || (joinTicks % 12) == 0) &&
                st.state == RTL_RADIO_S_IDLE && !st.scanning && _joinRetries < 5)
                retryJoin();
            nextMs = 250;
        }
    } else if (phase == kLinked) {
        if (st.state != RTL_RADIO_S_LINKED) {
            linkLost();
        } else {
            IOLockLock(_lock);
            memcpy(&_linkSt, &st, sizeof(_linkSt));
            IOLockUnlock(_lock);
            if (!nextMs)
                nextMs = 1000;
        }
    }

    if (nextMs)
        schedulePoll(nextMs);
}

IOReturn RTL8188VenturaController::startScan(const uint32_t *channels, uint32_t count, bool passive)
{
    if (_stopping || !_power)
        return kIOReturnNotReady;
    if (count > kScanReqMax)
        count = 0;

    uint32_t flags = passive ? RTL_RADIO_SCAN_PASSIVE : 0;
    struct rtl_radio_status st;
    radioStatus(&st);

    IOLockLock(_lock);
    if (_scanPending) {
        IOLockUnlock(_lock);
        return kIOReturnBusy;
    }
    if (_phase == kJoining) {
        _scanPending = true;
        _scanServe = true;
        _scanLinked = false;
        _scanTicks = 0;
        _scanChCount = count;
        if (count && channels)
            memcpy(_scanCh, channels, count * sizeof(uint32_t));
        IOLockUnlock(_lock);
        schedulePoll(1);
        return kIOReturnSuccess;
    }

    IOReturn r = (count && channels)
        ? radio(RTL_RADIO_FN_SCAN_START, (void *)channels, &count, &flags)
        : radio(RTL_RADIO_FN_SCAN_START, nullptr, nullptr, &flags);
    if (r == kIOReturnSuccess) {
        _scanPending = true;
        _scanServe = false;
        _scanLinked = (st.state == RTL_RADIO_S_LINKED);
        _scanTicks = 0;
        _scanChCount = count;
        if (count && channels)
            memcpy(_scanCh, channels, count * sizeof(uint32_t));
    }
    IOLockUnlock(_lock);

    if (r == kIOReturnSuccess)
        schedulePoll(500);
    return r;
}

void RTL8188VenturaController::finishScan()
{
    uint32_t n = kScanMax;
    IOLockLock(_lock);
    if (radio(RTL_RADIO_FN_SCAN_COPY, _scanBss, &n) != kIOReturnSuccess)
        n = 0;
    if (n > kScanMax)
        n = kScanMax;

    uint32_t out = 0;
    uint32_t want = _scanChCount;
    for (uint32_t i = 0; i < n && out < kScanMax; i++) {
        const struct rtl_radio_bss *b = &_scanBss[i];
        bool asked = (want == 0);
        for (uint32_t j = 0; j < want && !asked; j++)
            asked = (b->channel == _scanCh[j]);
        if (!asked)
            continue;

        struct rtl_ventura_scan_result *sr = &_scanResults[out];
        bzero(sr, sizeof(*sr));
        sr->version = APPLE80211_VERSION;
        sr->asr_channel.version = APPLE80211_VERSION;
        sr->asr_channel.channel = b->channel;
        sr->asr_channel.flags = ((b->band == RTL_RADIO_BAND_5G) ? APPLE80211_C_FLAG_5GHZ : APPLE80211_C_FLAG_2GHZ)
                              | APPLE80211_C_FLAG_ACTIVE | APPLE80211_C_FLAG_20MHZ;
        sr->asr_noise = -95;
        sr->asr_rssi = b->rssi_dbm;
        sr->asr_snr = (b->rssi_dbm > -95) ? (int16_t)(b->rssi_dbm + 95) : 0;
        sr->asr_beacon_int = (int16_t)(b->intval ? b->intval : 100);
        sr->asr_cap = (int16_t)b->capinfo;
        memcpy(sr->asr_bssid, b->bssid, 6);
        sr->asr_ssid_len = (b->ssid_len <= 32) ? b->ssid_len : 32;
        memcpy(sr->asr_ssid, b->ssid, sr->asr_ssid_len);
        sr->asr_age = 0;

        /* Standard 2.4 / 5 GHz basic rate list */
        static const uint32_t kRates2G[] = { 1, 2, 5, 11, 6, 9, 12, 18, 24, 36, 48, 54 };
        static const uint32_t kRates5G[] = { 6, 9, 12, 18, 24, 36, 48, 54 };
        const uint32_t *rt = (b->band == RTL_RADIO_BAND_5G) ? kRates5G : kRates2G;
        uint8_t nrt = (b->band == RTL_RADIO_BAND_5G) ? (uint8_t)(sizeof(kRates5G) / sizeof(kRates5G[0]))
                                                     : (uint8_t)(sizeof(kRates2G) / sizeof(kRates2G[0]));
        sr->asr_nrates = nrt;
        for (uint8_t k = 0; k < nrt && k < APPLE80211_MAX_RATES; k++)
            sr->asr_rates[k] = rt[k];

        uint16_t ieLen = b->ies_len;
        if (ieLen > sizeof(sr->asr_ie_data))
            ieLen = sizeof(sr->asr_ie_data);
        memcpy(sr->asr_ie_data, b->ies, ieLen);
        sr->asr_ie_len = (int16_t)ieLen;
        out++;
    }

    _scanCount = out;
    _scanCursor = 0;
    _scanPending = false;
    _scanServe = false;
    IOLockUnlock(_lock);

    char cc[2] = { 'U', 'S' };
    if (extractCountryCode(cc)) {
        _countryCode[0] = cc[0];
        _countryCode[1] = cc[1];
        _countryCode[2] = '\0';
    }

    logMsg("scan done: %u BSS from radio, %u reported", n, out);
    postInterfaceMessage(APPLE80211_M_SCAN_DONE);
}

IOReturn RTL8188VenturaController::startJoin(const struct rtl_radio_join *j)
{
    if (_stopping || !_power)
        return kIOReturnNotReady;

    setDataPath(false);
    syncMac();

    IOLockLock(_lock);
    struct rtl_radio_join req;
    memcpy(&req, j, sizeof(req));
    IOReturn r = radio(RTL_RADIO_FN_JOIN, &req);
    if (r == kIOReturnSuccess) {
        _phase = kJoining;
        _joinTicks = 0;
        _joinRetries = 0;
        _joinTrace = ~0u;
        memcpy(&_joinReq, j, sizeof(_joinReq));
        if (j->is_sae)
            bzero(_joinReq.sae_password, sizeof(_joinReq.sae_password));
    }
    bzero(&req, sizeof(req));
    IOLockUnlock(_lock);

    logMsg("join start: ssid_len=%u has_pmk=%u -> 0x%x", j->ssid_len, j->has_pmk, r);
    if (r == kIOReturnSuccess)
        schedulePoll(500);
    return r;
}

void RTL8188VenturaController::retryJoin()
{
    IOLockLock(_lock);
    IOReturn r = kIOReturnNotReady;
    if (_phase == kJoining) {
        _joinRetries++;
        r = radio(RTL_RADIO_FN_JOIN, &_joinReq);
    }
    uint32_t n = _joinRetries;
    IOLockUnlock(_lock);
    logMsg("join retry %u -> 0x%x", n, r);
}

void RTL8188VenturaController::reportJoin(bool ok, const struct rtl_radio_status *st)
{
    IOLockLock(_lock);
    bool current = (_phase == kJoining);
    if (current) {
        _phase = ok ? kLinked : kIdle;
        if (ok) {
            memcpy(&_linkSt, st, sizeof(_linkSt));
            _lastLinkDown = false;
            _lastVoluntaryLeave = false;
            _lastReason = 0;
        } else {
            bzero(&_joinReq, sizeof(_joinReq));
            _lastLinkDown = true;
            _lastVoluntaryLeave = false;
            _lastReason = 1;
        }
    }
    IOLockUnlock(_lock);
    if (!current)
        return;

    logMsg("join %s (ticks=%u retries=%u ch=%u rssi=%d)",
           ok ? "complete" : "failed", _joinTicks, _joinRetries, st->channel, st->rssi_dbm);

    if (ok) {
        setDataPath(true);
        uint32_t mbps = descRateMbps(st->tx_rate, st->bss_bw, st->tx_sgi);
        updateMediumLink(true, mbps);
        postInterfaceMessage(APPLE80211_M_SSID_CHANGED);
        postInterfaceMessage(APPLE80211_M_BSSID_CHANGED);
        postInterfaceMessage(APPLE80211_M_RSN_HANDSHAKE_DONE);
    } else {
        radio(RTL_RADIO_FN_LEAVE);
        updateMediumLink(false, 0);
    }

    postInterfaceMessage(APPLE80211_M_ASSOC_DONE);
    postInterfaceMessage(APPLE80211_M_LINK_CHANGED);
}

void RTL8188VenturaController::leave(bool notify, bool voluntary, uint32_t reason, const char *why)
{
    IOLockLock(_lock);
    Phase prev = _phase;
    bool wasLinked = (_phase == kLinked);
    bool owned = (_phase != kIdle);
    _phase = kIdle;
    bzero(&_joinReq, sizeof(_joinReq));
    _rsnIeLen = 0;
    if (wasLinked) {
        _lastLinkDown = true;
        _lastVoluntaryLeave = voluntary;
        _lastReason = reason;
    }
    IOLockUnlock(_lock);

    if (!owned)
        return;
    logMsg("leave(%s): phase=%u reason=%u", why ? why : "?", (uint32_t)prev, reason);
    setDataPath(false);
    radio(RTL_RADIO_FN_LEAVE);
    updateMediumLink(false, 0);
    if (notify && wasLinked) {
        postInterfaceMessage(APPLE80211_M_DEAUTH_RECEIVED);
        postInterfaceMessage(APPLE80211_M_LINK_CHANGED);
    }
}

void RTL8188VenturaController::linkLost()
{
    IOLockLock(_lock);
    bool wasLinked = (_phase == kLinked);
    _phase = kIdle;
    bzero(&_joinReq, sizeof(_joinReq));
    if (wasLinked) {
        _lastLinkDown = true;
        _lastVoluntaryLeave = false;
        _lastReason = 1;
    }
    IOLockUnlock(_lock);

    if (!wasLinked)
        return;
    logMsg("link lost");
    setDataPath(false);
    radio(RTL_RADIO_FN_LEAVE);
    updateMediumLink(false, 0);
    postInterfaceMessage(APPLE80211_M_DEAUTH_RECEIVED);
    postInterfaceMessage(APPLE80211_M_LINK_CHANGED);
}

bool RTL8188VenturaController::extractCountryCode(char cc[2]) const
{
    bool found = false;
    IOLockLock(_lock);
    bool linked = (_phase == kLinked);
    for (uint32_t i = 0; linked && i < _scanCount && !found; i++) {
        if (memcmp(_scanBss[i].bssid, _linkSt.bssid, 6) == 0)
            found = ieExtractCountry(&_scanBss[i], cc);
    }
    for (uint32_t i = 0; i < _scanCount && !found; i++)
        found = ieExtractCountry(&_scanBss[i], cc);
    IOLockUnlock(_lock);
    return found;
}

/* =========================================================================
 * Experimental AWDL Channel-6 Monitor / Diagnostic Hook (rtlawdl=1)
 * ========================================================================= */
void RTL8188VenturaController::setupAwdlDiag()
{
    if (!_awdlArmed)
        return;
    IOReturn r = radio(RTL_RADIO_FN_AWDL_HOOK,
                       (void *)&RTL8188VenturaController::awdlRxHook,
                       this);
    _awdlHookAttached = (r == kIOReturnSuccess);

    /* Probe optional ABI-2 AWDL ops without changing radio channel/state. */
    uint32_t dummyLen = 0;
    IOReturn rTx = radioTx80211(nullptr, &dummyLen);
    _awdlTx80211Checked = (rTx != kIOReturnUnsupported);

    IOReturn rPort = radioAwdlPort(nullptr);
    _awdlPortChecked = (rPort != kIOReturnUnsupported);

    IOReturn rOff = radioAwdlOffch(0);
    _awdlOffchChecked = (rOff != kIOReturnUnsupported);

    logMsg("experimental AWDL Ch6 diag: hook=0x%x tx80211=0x%x port=0x%x offch=0x%x",
           r, rTx, rPort, rOff);
    publishAwdlDiag();
}

void RTL8188VenturaController::teardownAwdlDiag()
{
    if (!_awdlHookAttached)
        return;
    _awdlHookAttached = false;
    radio(RTL_RADIO_FN_AWDL_HOOK, nullptr, nullptr);
    radioAwdlPort(nullptr);
}

void RTL8188VenturaController::awdlRxHook(void *ctx, const uint8_t *frame, uint32_t len,
                                          int8_t rssi_dbm, uint8_t channel)
{
    RTL8188VenturaController *me = (RTL8188VenturaController *)ctx;
    if (!me || !me->_awdlHookAttached || !frame || len < 24)
        return;

    uint64_t now = uptimeMs();
    bool kick = false;
    IOLockLock(me->_awdlDiagLock);
    me->_awdlRxFrames++;
    me->_awdlRxBytes += len;
    me->_awdlLastChan = channel;
    me->_awdlLastRssi = rssi_dbm;
    me->_awdlLastLen = len;
    memcpy(me->_awdlLastSrc, frame + 10, 6);
    /* AWDL Action Frame subtype sits at byte 32 (24B MAC hdr + 8B Apple AF hdr) */
    me->_awdlLastSubtype = (len >= 33 && (frame[0] & 0xFC) == 0xD0) ? frame[32] : 0;
    if (now - me->_awdlLastPublishMs >= 1000) {
        me->_awdlLastPublishMs = now;
        kick = true;
    }
    IOLockUnlock(me->_awdlDiagLock);

    if (kick && me->_awdlDiagCall && !me->_stopping)
        thread_call_enter(me->_awdlDiagCall);
}

void RTL8188VenturaController::awdlDiagEntry(thread_call_param_t p0, thread_call_param_t)
{
    ((RTL8188VenturaController *)p0)->publishAwdlDiag();
}

void RTL8188VenturaController::publishAwdlDiag()
{
    if (!_awdlDiagLock)
        return;

    IOLockLock(_awdlDiagLock);
    uint64_t frames = _awdlRxFrames;
    uint64_t bytes = _awdlRxBytes;
    uint8_t ch = _awdlLastChan;
    int8_t rssi = _awdlLastRssi;
    uint32_t lastLen = _awdlLastLen;
    uint8_t subtype = _awdlLastSubtype;
    uint8_t src[6];
    memcpy(src, _awdlLastSrc, 6);
    IOLockUnlock(_awdlDiagLock);

    OSDictionary *dict = OSDictionary::withCapacity(14);
    if (!dict)
        return;

    auto putU64 = [&](const char *k, uint64_t v) {
        OSNumber *n = OSNumber::withNumber(v, 64);
        if (n) { dict->setObject(k, n); n->release(); }
    };
    auto putBool = [&](const char *k, bool v) {
        dict->setObject(k, v ? kOSBooleanTrue : kOSBooleanFalse);
    };

    putBool("armed", _awdlArmed);
    putBool("hookAttached", _awdlHookAttached);
    putBool("tx80211Supported", _awdlTx80211Checked);
    putBool("awdlPortSupported", _awdlPortChecked);
    putBool("awdlOffchSupported", _awdlOffchChecked);
    putU64("rxFrames", frames);
    putU64("rxBytes", bytes);
    putU64("lastChannel", ch);
    putU64("lastRssi", (uint64_t)(int64_t)rssi);
    putU64("lastLen", lastLen);
    putU64("lastActionSubtype", subtype);

    char macStr[24];
    snprintf(macStr, sizeof(macStr), "%02x:%02x:%02x:%02x:%02x:%02x",
             src[0], src[1], src[2], src[3], src[4], src[5]);
    if (OSString *s = OSString::withCString(macStr)) {
        dict->setObject("lastSrcMac", s);
        s->release();
    }
    if (OSString *note = OSString::withCString(
            "Experimental Ch6 monitor; full awdl0 on Ventura requires IO80211P2PInterface vtable matching")) {
        dict->setObject("note", note);
        note->release();
    }

    setProperty(kAwdlDiagProp, dict);
    if (_radio)
        _radio->setProperty(kAwdlDiagProp, dict);
    dict->release();
}

/* =========================================================================
 * Classic IO80211Controller::apple80211Request Dispatcher & Pure Virtuals
 * ========================================================================= */
SInt32 RTL8188VenturaController::stopDMA()
{
    return 0;
}

UInt32 RTL8188VenturaController::hardwareOutputQueueDepth(IO80211Interface *)
{
    return kTxQueueCap;
}

SInt32 RTL8188VenturaController::performCountryCodeOperation(IO80211Interface *, IO80211CountryCodeOp)
{
    return 0;
}

SInt32 RTL8188VenturaController::enableFeature(IO80211FeatureCode, void *)
{
    return 0;
}

SInt32 RTL8188VenturaController::apple80211Request(UInt32 request_type, int request_number,
                                                   IO80211Interface *interface, void *data)
{
    if (_stopping)
        return kIOReturnNotReady;
    if (request_type == SIOCGA80211)
        return handleGet(request_number, interface, data);
    if (request_type == SIOCSA80211)
        return handleSet(request_number, interface, data);
    return kIOReturnUnsupported;
}

SInt32 RTL8188VenturaController::handleGet(int req, IO80211Interface *, void *data)
{
    if (!data)
        return kIOReturnBadArgument;

    switch (req) {
    case APPLE80211_IOC_POWER:
        return getPOWER((struct apple80211_power_data *)data);
    case APPLE80211_IOC_SSID:
        return getSSID((struct apple80211_ssid_data *)data);
    case APPLE80211_IOC_BSSID:
        return getBSSID((struct apple80211_bssid_data *)data);
    case APPLE80211_IOC_CHANNEL:
        return getCHANNEL((struct apple80211_channel_data *)data);
    case APPLE80211_IOC_STATE:
        return getSTATE((struct apple80211_state_data *)data);
    case APPLE80211_IOC_OP_MODE:
        return getOP_MODE((struct apple80211_opmode_data *)data);
    case APPLE80211_IOC_AUTH_TYPE:
        return getAUTH_TYPE((struct apple80211_authtype_data *)data);
    case APPLE80211_IOC_PHY_MODE:
        return getPHY_MODE((struct apple80211_phymode_data *)data);
    case APPLE80211_IOC_SUPPORTED_CHANNELS:
    case APPLE80211_IOC_HW_SUPPORTED_CHANNELS:
        return getSUPPORTED_CHANNELS((struct apple80211_sup_channel_data *)data);
    case APPLE80211_IOC_CARD_CAPABILITIES:
        return getCARD_CAPABILITIES((struct apple80211_capability_data *)data);
    case APPLE80211_IOC_COUNTRY_CODE:
        return getCOUNTRY_CODE((struct apple80211_country_code_data *)data);
    case APPLE80211_IOC_LOCALE: {
        auto *ld = (struct rtl_ventura_locale_data *)data;
        ld->version = APPLE80211_VERSION;
        ld->locale = APPLE80211_LOCALE_FCC;
        return kIOReturnSuccess;
    }
    case APPLE80211_IOC_ASSOCIATE_RESULT: {
        auto *ar = (struct rtl_ventura_assoc_result_data *)data;
        bzero(ar, sizeof(*ar));
        ar->version = APPLE80211_VERSION;
        if (_phase == kLinked) {
            ar->result = APPLE80211_RESULT_SUCCESS;
            return kIOReturnSuccess;
        }
        if (_phase == kJoining) {
            ar->result = APPLE80211_RESULT_UNAVAILABLE;
            return kIOReturnSuccess;
        }
        ar->result = APPLE80211_RESULT_UNAVAILABLE;
        return kIOReturnError;
    }
    case APPLE80211_IOC_ASSOCIATION_STATUS: {
        auto *as = (struct rtl_ventura_assoc_status_data *)data;
        bzero(as, sizeof(*as));
        as->version = APPLE80211_VERSION;
        as->status = (_phase == kLinked) ? APPLE80211_STATUS_SUCCESS : APPLE80211_STATUS_UNAVAILABLE;
        return kIOReturnSuccess;
    }
    case APPLE80211_IOC_RSN_IE: {
        auto *ri = (struct rtl_ventura_rsn_ie_data *)data;
        bzero(ri, sizeof(*ri));
        ri->version = APPLE80211_VERSION;
        IOLockLock(_lock);
        uint32_t len = _rsnIeLen;
        if (len > APPLE80211_MAX_RSN_IE_LEN)
            len = APPLE80211_MAX_RSN_IE_LEN;
        ri->len = (uint16_t)len;
        if (len > 0)
            memcpy(ri->ie, _rsnIe, len);
        IOLockUnlock(_lock);
        return kIOReturnSuccess;
    }
    case APPLE80211_IOC_DEAUTH: {
        auto *da = (struct rtl_ventura_deauth_data *)data;
        bzero(da, sizeof(*da));
        da->version = APPLE80211_VERSION;
        da->deauth_reason = _lastReason;
        return kIOReturnSuccess;
    }
    case APPLE80211_IOC_RSSI:
        return getRSSI((struct apple80211_rssi_data *)data);
    case APPLE80211_IOC_NOISE:
        return getNOISE((struct apple80211_noise_data *)data);
    case APPLE80211_IOC_RATE:
        return getRATE((struct apple80211_rate_data *)data);
    case APPLE80211_IOC_RATE_SET:
        return getRATE_SET((struct apple80211_rate_set_data *)data);
    case APPLE80211_IOC_MCS:
        return getMCS((struct apple80211_mcs_data *)data);
    case APPLE80211_IOC_HT_CAPABILITY:
        return getHT_CAPABILITY((struct apple80211_ht_capability *)data);
    case APPLE80211_IOC_TXPOWER:
        return getTXPOWER((struct apple80211_txpower_data *)data);
    case APPLE80211_IOC_DRIVER_VERSION:
        return getDRIVER_VERSION((struct apple80211_version_data *)data);
    case APPLE80211_IOC_HARDWARE_VERSION:
        return getHARDWARE_VERSION((struct apple80211_version_data *)data);
    case APPLE80211_IOC_SCAN_RESULT:
        return getSCAN_RESULT((struct apple80211_scan_result **)data);
    case APPLE80211_IOC_LINK_CHANGED_EVENT_DATA:
        return getLINK_CHANGED_EVENT_DATA((struct apple80211_link_changed_event_data *)data);
    case APPLE80211_IOC_POWERSAVE:
    case APPLE80211_IOC_PROTMODE:
    case APPLE80211_IOC_INT_MIT:
    case APPLE80211_IOC_WOW_ENABLED:
        *(uint32_t *)data = APPLE80211_VERSION;
        return kIOReturnSuccess;
    default:
        return kIOReturnUnsupported;
    }
}

SInt32 RTL8188VenturaController::handleSet(int req, IO80211Interface *, void *data)
{
    switch (req) {
    case APPLE80211_IOC_POWER:
        return setPOWER((struct apple80211_power_data *)data);
    case APPLE80211_IOC_SSID:
        return setSSID((struct apple80211_ssid_data *)data);
    case APPLE80211_IOC_BSSID:
        return setBSSID((struct apple80211_bssid_data *)data);
    case APPLE80211_IOC_CHANNEL:
        return setCHANNEL((struct apple80211_channel_data *)data);
    case APPLE80211_IOC_AUTH_TYPE:
        return setAUTH_TYPE((struct apple80211_authtype_data *)data);
    case APPLE80211_IOC_COUNTRY_CODE:
        return setCOUNTRY_CODE((struct apple80211_country_code_data *)data);
    case APPLE80211_IOC_TXPOWER:
        return setTXPOWER((struct apple80211_txpower_data *)data);
    case APPLE80211_IOC_SCAN_REQ:
        return setSCAN_REQ((struct apple80211_scan_data *)data);
    case APPLE80211_IOC_SCAN_REQ_MULTIPLE:
        return setSCAN_REQ_MULTIPLE(data);
    case APPLE80211_IOC_ASSOCIATE:
        return setASSOCIATE((struct apple80211_assoc_data *)data);
    case APPLE80211_IOC_DISASSOCIATE:
    case APPLE80211_IOC_STA_DISASSOCIATE:
        return setDISASSOCIATE(data);
    case APPLE80211_IOC_SCANCACHE_CLEAR:
        IOLockLock(_lock);
        _scanCursor = 0;
        IOLockUnlock(_lock);
        return kIOReturnSuccess;
    case APPLE80211_IOC_CIPHER_KEY:
        return setCIPHER_KEY((struct apple80211_key *)data);
    case APPLE80211_IOC_RSN_IE: {
        if (data) {
            auto *ri = (const struct rtl_ventura_rsn_ie_data *)data;
            uint32_t len = ri->len;
            if (len > APPLE80211_MAX_RSN_IE_LEN)
                len = APPLE80211_MAX_RSN_IE_LEN;
            IOLockLock(_lock);
            _rsnIeLen = len;
            if (len > 0)
                memcpy(_rsnIe, ri->ie, len);
            IOLockUnlock(_lock);
        }
        return kIOReturnSuccess;
    }
    case APPLE80211_IOC_POWERSAVE:
    case APPLE80211_IOC_PROTMODE:
    case APPLE80211_IOC_INT_MIT:
    case APPLE80211_IOC_TX_ANTENNA:
    case APPLE80211_IOC_ANTENNA_DIVERSITY:
    case APPLE80211_IOC_WOW_PARAMETERS:
    case APPLE80211_IOC_WOW_ENABLED:
    case APPLE80211_IOC_DEAUTH:
        return kIOReturnSuccess;
    default:
        return kIOReturnUnsupported;
    }
}

/* =========================================================================
 * Individual IOCTL Implementations
 * ========================================================================= */
SInt32 RTL8188VenturaController::getPOWER(struct apple80211_power_data *pd)
{
    bzero(pd, sizeof(*pd));
    pd->version = APPLE80211_VERSION;
    pd->num_radios = 1;
    pd->power_state[0] = _power;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setPOWER(struct apple80211_power_data *pd)
{
    if (!pd)
        return kIOReturnBadArgument;
    uint32_t next = pd->power_state[0] ? 1 : 0;
    if (next != _power) {
        logMsg("setPOWER: %u -> %u", _power, next);
        _power = next;
        if (!_power)
            leave(true, true, 3, "setPOWER(0)");
        postInterfaceMessage(APPLE80211_M_POWER_CHANGED);
    }
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getSSID(struct apple80211_ssid_data *sd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    bzero(sd, sizeof(*sd));
    sd->version = APPLE80211_VERSION;
    sd->ssid_len = (st.ssid_len <= APPLE80211_MAX_SSID_LEN) ? st.ssid_len : APPLE80211_MAX_SSID_LEN;
    memcpy(sd->ssid_bytes, st.ssid, sd->ssid_len);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setSSID(struct apple80211_ssid_data *sd)
{
    if (!sd || sd->ssid_len > APPLE80211_MAX_SSID_LEN)
        return kIOReturnBadArgument;
    if (sd->ssid_len == 0) {
        logMsg("setSSID: len=0 (no-op, phase=%u)", (uint32_t)_phase);
        return kIOReturnSuccess;
    }
    /* Open-network quick join when setSSID is issued directly. */
    struct rtl_radio_join j;
    bzero(&j, sizeof(j));
    j.ssid_len = (uint8_t)sd->ssid_len;
    memcpy(j.ssid, sd->ssid_bytes, j.ssid_len);
    return startJoin(&j);
}

SInt32 RTL8188VenturaController::getBSSID(struct apple80211_bssid_data *bd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    bzero(bd, sizeof(*bd));
    bd->version = APPLE80211_VERSION;
    memcpy(bd->bssid.octet, st.bssid, 6);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setBSSID(struct apple80211_bssid_data *bd)
{
    if (!bd)
        return kIOReturnBadArgument;
    IOLockLock(_lock);
    memcpy(_joinReq.bssid, bd->bssid.octet, 6);
    IOLockUnlock(_lock);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getCHANNEL(struct apple80211_channel_data *cd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess) {
        if (radioStatus(&st) != kIOReturnSuccess || !st.idle_channel)
            return ERR_NOT_ASSOCIATED;
        bzero(cd, sizeof(*cd));
        cd->version = APPLE80211_VERSION;
        cd->channel.version = APPLE80211_VERSION;
        cd->channel.channel = st.idle_channel;
        cd->channel.flags = chanFlags(st.idle_channel <= 14 ? RTL_RADIO_BAND_2G : RTL_RADIO_BAND_5G,
                                      RTL_RADIO_BW_20);
        return kIOReturnSuccess;
    }
    bzero(cd, sizeof(*cd));
    cd->version = APPLE80211_VERSION;
    cd->channel.version = APPLE80211_VERSION;
    cd->channel.channel = st.channel;
    cd->channel.flags = chanFlags(st.band, st.bss_bw);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setCHANNEL(struct apple80211_channel_data *cd)
{
    if (!cd)
        return kIOReturnBadArgument;
    uint32_t ch = cd->channel.channel;
    return radio(RTL_RADIO_FN_SET_CHANNEL, &ch);
}

SInt32 RTL8188VenturaController::getSTATE(struct apple80211_state_data *sd)
{
    bzero(sd, sizeof(*sd));
    sd->version = APPLE80211_VERSION;
    struct rtl_radio_status st;
    bool radioOk = (radioStatus(&st) == kIOReturnSuccess);

    IOLockLock(_lock);
    Phase phase = _phase;
    bool scanning = _scanPending;
    IOLockUnlock(_lock);

    if (phase == kLinked && radioOk && st.state == RTL_RADIO_S_LINKED) {
        sd->state = APPLE80211_S_RUN;
    } else if (phase == kJoining) {
        sd->state = (radioOk && st.state == RTL_RADIO_S_LINKED)
            ? APPLE80211_S_ASSOC : APPLE80211_S_AUTH;
    } else if (scanning || (radioOk && st.state == RTL_RADIO_S_SCAN)) {
        sd->state = APPLE80211_S_SCAN;
    } else {
        sd->state = APPLE80211_S_INIT;
    }
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getOP_MODE(struct apple80211_opmode_data *od)
{
    bzero(od, sizeof(*od));
    od->version = APPLE80211_VERSION;
    od->op_mode = APPLE80211_M_STA;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getAUTH_TYPE(struct apple80211_authtype_data *ad)
{
    bzero(ad, sizeof(*ad));
    ad->version = APPLE80211_VERSION;
    struct rtl_radio_status st;
    if (linkStatus(&st) == kIOReturnSuccess) {
        ad->authtype_lower = APPLE80211_AUTHTYPE_OPEN;
        ad->authtype_upper = st.rsn ? APPLE80211_AUTHTYPE_WPA2_PSK : APPLE80211_AUTHTYPE_NONE;
    } else {
        ad->authtype_lower = _authLower;
        ad->authtype_upper = _authUpper;
    }
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setAUTH_TYPE(struct apple80211_authtype_data *ad)
{
    if (!ad)
        return kIOReturnBadArgument;
    _authLower = ad->authtype_lower;
    _authUpper = ad->authtype_upper;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getPHY_MODE(struct apple80211_phymode_data *pm)
{
    bzero(pm, sizeof(*pm));
    pm->version = APPLE80211_VERSION;
    pm->phy_mode = APPLE80211_MODE_AUTO | APPLE80211_MODE_11A |
                   APPLE80211_MODE_11B | APPLE80211_MODE_11G |
                   APPLE80211_MODE_11N | APPLE80211_MODE_11AC;
    struct rtl_radio_status st;
    if (linkStatus(&st) == kIOReturnSuccess) {
        if (st.tx_rate >= 0x2C)
            pm->active_phy_mode = APPLE80211_MODE_11AC;
        else if (st.tx_rate >= 0x0C)
            pm->active_phy_mode = APPLE80211_MODE_11N;
        else if (st.band == RTL_RADIO_BAND_5G)
            pm->active_phy_mode = APPLE80211_MODE_11A;
        else if (st.tx_rate >= 4)
            pm->active_phy_mode = APPLE80211_MODE_11G;
        else
            pm->active_phy_mode = APPLE80211_MODE_11B;
    } else {
        pm->active_phy_mode = APPLE80211_MODE_11N;
    }
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getSUPPORTED_CHANNELS(struct apple80211_sup_channel_data *cd)
{
    struct rtl_radio_chan ch[128];
    uint32_t n = 128;
    IOReturn r = radio(RTL_RADIO_FN_CHANNELS, ch, &n);
    if (r != kIOReturnSuccess)
        return r;

    bzero(cd, sizeof(*cd));
    cd->version = APPLE80211_VERSION;
    const uint32_t maxCap = (uint32_t)(sizeof(cd->supported_channels) / sizeof(cd->supported_channels[0]));
    uint32_t out = 0;
    for (uint32_t i = 0; i < n && out < maxCap; i++) {
        uint32_t f = chanFlags(ch[i].band, RTL_RADIO_BW_20);
        if (!ch[i].passive)
            f |= APPLE80211_C_FLAG_ACTIVE;
        if (ch[i].band == RTL_RADIO_BAND_5G && ch[i].channel >= 52 && ch[i].channel <= 144)
            f |= APPLE80211_C_FLAG_DFS;
        cd->supported_channels[out].version = APPLE80211_VERSION;
        cd->supported_channels[out].channel = ch[i].channel;
        cd->supported_channels[out].flags = f;
        out++;
    }
    cd->num_channels = out;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getCARD_CAPABILITIES(struct apple80211_capability_data *cd)
{
    bzero(cd, sizeof(*cd));
    cd->version = APPLE80211_VERSION;

    /* 2.4 GHz HT + WPA2/AES/TKIP/WEP/WME/SGI20/SGI40; bit layout matches IO80211Family. */
    auto setCap = [&](uint32_t bit) {
        uint32_t byteIdx = bit >> 3;
        if (byteIdx < sizeof(cd->capabilities))
            cd->capabilities[byteIdx] |= (uint8_t)(1u << (bit & 7));
    };

    setCap(APPLE80211_CAP_WEP);
    setCap(APPLE80211_CAP_TKIP);
    setCap(APPLE80211_CAP_AES);
    setCap(APPLE80211_CAP_AES_CCM);
    setCap(APPLE80211_CAP_PMGT);
    setCap(APPLE80211_CAP_TXPMGT);
    setCap(APPLE80211_CAP_SHSLOT);
    setCap(APPLE80211_CAP_SHPREAMBLE);
    setCap(APPLE80211_CAP_TKIPMIC);
    setCap(APPLE80211_CAP_WPA1);
    setCap(APPLE80211_CAP_WPA2);
    setCap(APPLE80211_CAP_WPA);
    setCap(APPLE80211_CAP_BURST);
    setCap(APPLE80211_CAP_WME);
    setCap(APPLE80211_CAP_SHORT_GI_20MHZ);
    setCap(APPLE80211_CAP_SHORT_GI_40MHZ);
    setCap(APPLE80211_CAP_TSN);

    /* Keep AWDL capability bit clear on Ventura: full software awdl0 requires
     * IO80211P2PInterface vtable matching not present in this classic kext. */
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getCOUNTRY_CODE(struct apple80211_country_code_data *cd)
{
    char cc[2] = { _countryCode[0], _countryCode[1] };
    extractCountryCode(cc);
    bzero(cd, sizeof(*cd));
    cd->version = APPLE80211_VERSION;
    cd->cc[0] = (uint8_t)cc[0];
    cd->cc[1] = (uint8_t)cc[1];
    if (sizeof(cd->cc) > 2)
        cd->cc[2] = 0;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setCOUNTRY_CODE(struct apple80211_country_code_data *cd)
{
    if (!cd)
        return kIOReturnBadArgument;
    if (cd->cc[0] >= 'A' && cd->cc[0] <= 'Z' && cd->cc[1] >= 'A' && cd->cc[1] <= 'Z') {
        _countryCode[0] = (char)cd->cc[0];
        _countryCode[1] = (char)cd->cc[1];
        _countryCode[2] = '\0';
        postInterfaceMessage(APPLE80211_M_COUNTRY_CODE_CHANGED);
    }
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getRSSI(struct apple80211_rssi_data *rd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    bzero(rd, sizeof(*rd));
    rd->version = APPLE80211_VERSION;
    rd->num_radios = 1;
    rd->rssi_unit = APPLE80211_UNIT_DBM;
    rd->rssi[0] = st.rssi_dbm;
    rd->aggregate_rssi = st.rssi_dbm;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getNOISE(struct apple80211_noise_data *nd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    int32_t nf = (st.noise_dbm < -50 && st.noise_dbm > -110) ? st.noise_dbm : -95;
    bzero(nd, sizeof(*nd));
    nd->version = APPLE80211_VERSION;
    nd->num_radios = 1;
    nd->noise_unit = APPLE80211_UNIT_DBM;
    nd->noise[0] = nf;
    nd->aggregate_noise = nf;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getRATE(struct apple80211_rate_data *rd)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    bzero(rd, sizeof(*rd));
    rd->version = APPLE80211_VERSION;
    rd->num_radios = 1;
    rd->rate[0] = descRateMbps(st.tx_rate, st.bss_bw, st.tx_sgi);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getRATE_SET(struct apple80211_rate_set_data *rs)
{
    static const uint32_t kRates[] = { 1, 2, 5, 11, 6, 9, 12, 18, 24, 36, 48, 54 };
    bzero(rs, sizeof(*rs));
    rs->version = APPLE80211_VERSION;
    const uint16_t maxR = (uint16_t)(sizeof(rs->rates) / sizeof(rs->rates[0]));
    uint16_t n = (uint16_t)(sizeof(kRates) / sizeof(kRates[0]));
    if (n > maxR)
        n = maxR;
    rs->num_rates = n;
    for (uint16_t i = 0; i < n; i++)
        setRateSlot(rs->rates[i], kRates[i], (i < 4) ? 1u : 0u, 0);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getMCS(struct apple80211_mcs_data *md)
{
    struct rtl_radio_status st;
    if (linkStatus(&st) != kIOReturnSuccess)
        return ERR_NOT_ASSOCIATED;
    bzero(md, sizeof(*md));
    md->version = APPLE80211_VERSION;
    uint32_t idx = 0;
    if (st.tx_rate >= 0x2C)
        idx = (uint32_t)((st.tx_rate - 0x2C) % 10);
    else if (st.tx_rate >= 0x0C)
        idx = (uint32_t)(st.tx_rate - 0x0C);
    setMcsIndex(md, idx, 0);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getHT_CAPABILITY(struct apple80211_ht_capability *hc)
{
    /* 2.4 GHz HT Capabilities IE (id=0x2d, len=26): 20/40 MHz, SGI20/40, 1SS MCS 0-7 */
    static const uint8_t kHtIe[28] = {
        0x2d, 0x1a,
        0x6e, 0x00, /* HT Cap Info: 20/40 MHz, SM PS off, SGI20+SGI40 */
        0x1f,       /* A-MPDU params: max 64 KB, 16 us */
        0xff, 0x00, 0x00, 0x00, /* Rx MCS bitmask: MCS 0-7 */
    };
    bzero(hc, sizeof(*hc));
    hc->version = APPLE80211_VERSION;
    if (sizeof(*hc) >= 4 + sizeof(kHtIe))
        memcpy((uint8_t *)hc + 4, kHtIe, sizeof(kHtIe));
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getTXPOWER(struct apple80211_txpower_data *tp)
{
    bzero(tp, sizeof(*tp));
    tp->version = APPLE80211_VERSION;
    tp->txpower_unit = APPLE80211_UNIT_PERCENT;
    tp->txpower = _power ? 100 : 0;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setTXPOWER(struct apple80211_txpower_data *tp)
{
    (void)tp;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getDRIVER_VERSION(struct apple80211_version_data *vd)
{
    bzero(vd, sizeof(*vd));
    vd->version = APPLE80211_VERSION;
    strlcpy((char *)vd->string, "RTL8188AirLayerVentura 0.1.0 (RTLRadioABI v2)", sizeof(vd->string));
    vd->string_len = (uint16_t)strlen((const char *)vd->string);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getHARDWARE_VERSION(struct apple80211_version_data *vd)
{
    bzero(vd, sizeof(*vd));
    vd->version = APPLE80211_VERSION;
    const char *hw = "Realtek USB Wi-Fi (RTLRadioABI v2)";
    if (_radio) {
        if (OSString *s = OSDynamicCast(OSString, _radio->getProperty("IOModel")))
            hw = s->getCStringNoCopy();
        else if (OSString *s2 = OSDynamicCast(OSString, _radio->getProperty("Product Name")))
            hw = s2->getCStringNoCopy();
    }
    strlcpy((char *)vd->string, hw, sizeof(vd->string));
    vd->string_len = (uint16_t)strlen((const char *)vd->string);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setSCAN_REQ(struct apple80211_scan_data *sd)
{
    if (!sd)
        return kIOReturnBadArgument;
    uint32_t ch[kScanReqMax];
    uint32_t n = sd->num_channels;
    uint32_t cap = (uint32_t)(sizeof(sd->channels) / sizeof(sd->channels[0]));
    if (n > cap)
        n = cap;
    if (n > kScanReqMax)
        n = kScanReqMax;
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t c = sd->channels[i].channel;
        if (c > 0 && c <= 196)
            ch[k++] = c;
    }
    bool passive = (sd->scan_type == APPLE80211_SCAN_TYPE_PASSIVE);
    return startScan(k ? ch : nullptr, k, passive);
}

SInt32 RTL8188VenturaController::setSCAN_REQ_MULTIPLE(void *data)
{
    if (!data)
        return kIOReturnBadArgument;
    return startScan(nullptr, 0, false);
}

SInt32 RTL8188VenturaController::getSCAN_RESULT(struct apple80211_scan_result **sr)
{
    if (!sr)
        return kIOReturnBadArgument;

    IOLockLock(_lock);
    if (_scanCursor >= _scanCount) {
        *sr = nullptr;
        _scanCursor = 0;
        bool empty = (_scanCount == 0);
        IOLockUnlock(_lock);
        return empty ? 12 : 5;
    }
    *sr = (struct apple80211_scan_result *)&_scanResults[_scanCursor++];
    IOLockUnlock(_lock);
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setASSOCIATE(struct apple80211_assoc_data *ad)
{
    if (!ad)
        return kIOReturnBadArgument;
    if (_armed < 2)
        return kIOReturnUnsupported;
    if (ad->ad_ssid_len == 0 || ad->ad_ssid_len > APPLE80211_MAX_SSID_LEN)
        return kIOReturnBadArgument;
    if (ad->ad_auth_upper & APPLE80211_AUTHTYPE_WPA3_SAE) {
        logMsg("associate: WPA3-SAE unsupported by RTW88 ABI-2 station");
        return kIOReturnUnsupported;
    }

    IOLockLock(_lock);
    if (_phase == kJoining &&
        _joinReq.ssid_len == ad->ad_ssid_len &&
        memcmp(_joinReq.ssid, ad->ad_ssid, ad->ad_ssid_len) == 0) {
        uint32_t ticks = _joinTicks;
        IOLockUnlock(_lock);
        logMsg("associate: already joining same SSID (ticks=%u), keeping in-flight", ticks);
        return kIOReturnSuccess;
    }
    IOLockUnlock(_lock);

    static const uint8_t kBcastMac[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t kZeroMac[6]  = { 0, 0, 0, 0, 0, 0 };
    struct rtl_radio_join j;
    bzero(&j, sizeof(j));
    j.ssid_len = (uint8_t)ad->ad_ssid_len;
    memcpy(j.ssid, ad->ad_ssid, j.ssid_len);

    bool pinBssid = false;
    IOLockLock(_lock);
    if (memcmp(ad->ad_bssid.octet, kBcastMac, 6) != 0 &&
        memcmp(ad->ad_bssid.octet, kZeroMac, 6) != 0) {
        for (uint32_t i = 0; i < _scanCount && i < kScanMax; i++) {
            const struct rtl_ventura_scan_result &sr = _scanResults[i];
            if (sr.asr_ssid_len == j.ssid_len &&
                memcmp(sr.asr_ssid, j.ssid, j.ssid_len) == 0 &&
                memcmp(sr.asr_bssid, ad->ad_bssid.octet, 6) == 0 &&
                (sr.asr_channel.flags & APPLE80211_C_FLAG_2GHZ)) {
                memcpy(j.bssid, ad->ad_bssid.octet, 6);
                pinBssid = true;
                break;
            }
        }
    }

    uint32_t keyLen = ad->ad_key.key_len;
    if (keyLen > sizeof(ad->ad_key.key)) {
        IOLockUnlock(_lock);
        return kIOReturnBadArgument;
    }

    if (keyLen == 32) {
        j.has_pmk = 1;
        memcpy(j.pmk, ad->ad_key.key, 32);
    } else if (keyLen >= 8 && keyLen <= 63) {
        rtlPbkdf2Sha1(ad->ad_key.key, keyLen, j.ssid, j.ssid_len, j.pmk);
        j.has_pmk = 1;
    } else if (keyLen != 0) {
        IOLockUnlock(_lock);
        logMsg("associate: unsupported key_len=%u", keyLen);
        return kIOReturnUnsupported;
    }

    uint32_t rsnLen = 0;
    getAssocRsnIe(ad, _rsnIe, APPLE80211_MAX_RSN_IE_LEN, &rsnLen, 0);
    _rsnIeLen = rsnLen;
    _authLower = ad->ad_auth_lower;
    _authUpper = ad->ad_auth_upper;
    IOLockUnlock(_lock);

    logMsg("associate: auth_lo=0x%x auth_hi=0x%x key_len=%u rsn_len=%u bssid=%02x:%02x:%02x:%02x:%02x:%02x (pinned=%u)",
           ad->ad_auth_lower, ad->ad_auth_upper, keyLen, rsnLen,
           ad->ad_bssid.octet[0], ad->ad_bssid.octet[1], ad->ad_bssid.octet[2],
           ad->ad_bssid.octet[3], ad->ad_bssid.octet[4], ad->ad_bssid.octet[5],
           pinBssid ? 1u : 0u);
    IOReturn r = startJoin(&j);
    bzero(&j, sizeof(j));
    return r;
}

SInt32 RTL8188VenturaController::setDISASSOCIATE(void *data)
{
    (void)data;
    IOLockLock(_lock);
    if (_phase == kJoining) {
        uint32_t ticks = _joinTicks;
        IOLockUnlock(_lock);
        logMsg("disassociate: ignored while joining (ticks=%u)", ticks);
        return kIOReturnSuccess;
    }
    IOLockUnlock(_lock);
    leave(true, true, 3, "setDISASSOCIATE");
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::setCIPHER_KEY(struct apple80211_key *key)
{
    /* The radio's net80211 supplicant drives the 4-way handshake from the PMK. */
    (void)key;
    return kIOReturnSuccess;
}

SInt32 RTL8188VenturaController::getLINK_CHANGED_EVENT_DATA(struct apple80211_link_changed_event_data *ed)
{
    bzero(ed, sizeof(*ed));
    struct rtl_radio_status st;
    if (linkStatus(&st) == kIOReturnSuccess) {
        int32_t nf = (st.noise_dbm < -50 && st.noise_dbm > -110) ? st.noise_dbm : -95;
        int32_t snr = (st.rssi_dbm > nf) ? (st.rssi_dbm - nf) : 0;
        setLinkDownField(ed, false, 0);
        ed->rssi = (uint32_t)st.rssi_dbm;
        ed->nf = (uint16_t)nf;
        ed->snr = (uint16_t)snr;
        ed->cca = 0;
        ed->voluntary = false;
        ed->reason = 0;
    } else {
        setLinkDownField(ed, _lastLinkDown, 0);
        ed->voluntary = _lastVoluntaryLeave;
        ed->reason = _lastReason;
    }
    return kIOReturnSuccess;
}
