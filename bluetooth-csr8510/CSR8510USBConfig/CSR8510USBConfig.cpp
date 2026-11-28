// SPDX-License-Identifier: GPL-2.0-only
/*
 * CSR8510USBConfig.cpp — USB config + Lilu bluetoothd patch for CSR8510 A10 (0A12:0001)
 * on macOS 12+ (specifically bcdDevice 0x0134 clones with only alt settings 0..2).
 *
 * 1. CSR8510USBConfig (IOUSBHostDevice match): calls setConfiguration(bConfigurationValue, true)
 *    if unconfigured, then immediately closes its open session so bluetoothd (bm3_usb) can open
 *    the spawned IOUSBHostInterface nodes via USBDeviceOpenSeize.
 * 2. CSR8510LiluHost (IOResources match) + Lilu _cs_validate_page hook:
 *    Patches bluetoothd's FoundBluetoothInterfaces() Isoch alternate-setting loop bound from 6
 *    down to 3 (alt=0..2), allowing macOS bluetoothd to accept genuine & clone 0A12:0001
 *    dongles on the native THIRD_PARTY_DONGLE (standard HCI) transport path.
 */
#include <Headers/plugin_start.hpp>
#include <Headers/kern_api.hpp>
#include <Headers/kern_user.hpp>
#include <Headers/kern_util.hpp>
#include <Headers/kern_version.hpp>

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/StandardUSB.h>
#include <libkern/OSAtomic.h>
#include <sys/vnode.h>

#define MODULE_SHORT "csr8510"

class CSR8510USBConfig : public IOService {
    OSDeclareDefaultStructors(CSR8510USBConfig)
public:
    bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(CSR8510USBConfig, IOService)

bool CSR8510USBConfig::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;

    IOUSBHostDevice *dev = OSDynamicCast(IOUSBHostDevice, provider);
    if (!dev)
        return false;

    if (dev->getConfigurationDescriptor() != nullptr) {
        IOLog("CSR8510USBConfig: 0x0A12:0x0001 already configured\n");
        registerService();
        return true;
    }

    const StandardUSB::ConfigurationDescriptor *cfg = dev->getConfigurationDescriptor(0);
    if (!cfg) {
        IOLog("CSR8510USBConfig: missing configuration descriptor 0\n");
        return false;
    }

    if (!dev->open(this)) {
        IOLog("CSR8510USBConfig: failed to open IOUSBHostDevice\n");
        return false;
    }

    const uint8_t cfgVal = cfg->bConfigurationValue ? cfg->bConfigurationValue : 1;
    const IOReturn kr = dev->setConfiguration(cfgVal, true);
    dev->close(this);

    if (kr != kIOReturnSuccess) {
        IOLog("CSR8510USBConfig: setConfiguration(%u) failed: 0x%x\n", cfgVal, kr);
        return false;
    }

    IOLog("CSR8510USBConfig: configured CSR8510 (config=%u) and published interfaces\n", cfgVal);
    registerService();
    return true;
}

class EXPORT CSR8510LiluHost : public IOService {
    OSDeclareDefaultStructors(CSR8510LiluHost)
public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
};

OSDefineMetaClassAndStructors(CSR8510LiluHost, IOService)

IOService *CSR8510LiluHost::probe(IOService *provider, SInt32 *score)
{
    return ADDPR(startSuccess) ? IOService::probe(provider, score) : nullptr;
}

bool CSR8510LiluHost::start(IOService *provider)
{
    if (!IOService::start(provider))
        return false;
    setProperty("VersionInfo", kextVersion);
    registerService();
    return true;
}

static mach_vm_address_t orig_cs_validate {};
static volatile SInt32 gPatchedCount = 0;

static void patched_cs_validate_page(vnode_t vp, memory_object_t pager,
                                     memory_object_offset_t page_offset, const void *data,
                                     int *validated_p, int *tainted_p, int *nx_p)
{
    char path[PATH_MAX];
    int pathlen = PATH_MAX;
    FunctionCast(patched_cs_validate_page, orig_cs_validate)(vp, pager, page_offset, data,
                                                             validated_p, tainted_p, nx_p);

    if (vn_getpath(vp, path, &pathlen) != 0 || strcmp(path, "/usr/sbin/bluetoothd") != 0)
        return;

    uint8_t *buf = const_cast<uint8_t *>(static_cast<const uint8_t *>(data));
    const size_t pageBytes = static_cast<size_t>(PAGE_SIZE);

    for (size_t p = 0; p + 16 < pageBytes; p++) {
        if (buf[p] != 0x83 || (buf[p + 1] & 0xF8) != 0xF8 || buf[p + 2] != 0x06)
            continue;

        size_t after = 0;
        if (p + 9 < pageBytes && buf[p + 3] == 0x0F && buf[p + 4] == 0x85 &&
            buf[p + 7] == 0xFF && buf[p + 8] == 0xFF) {
            after = p + 9;
        } else if (buf[p + 3] == 0x75 && buf[p + 4] >= 0x80) {
            after = p + 5;
        } else {
            continue;
        }

        size_t foundClose = 0;
        const size_t closeMax = (after + 24 < pageBytes - 3) ? (after + 24) : (pageBytes - 3);
        for (size_t q = after; q <= closeMax; q++) {
            if (buf[q] == 0xFF && (buf[q + 1] & 0xF8) == 0x50 && buf[q + 2] == 0x48) {
                foundClose = q;
                break;
            }
        }
        if (!foundClose)
            continue;

        const size_t cmp2Max = (foundClose + 64 < pageBytes - 4) ? (foundClose + 64) : (pageBytes - 4);
        for (size_t r = foundClose + 3; r <= cmp2Max; r++) {
            if (buf[r] == 0x83 && (buf[r + 1] & 0xF8) == 0xF8 &&
                buf[r + 2] == 0x06 && buf[r + 3] == 0x75) {
                buf[p + 2] = 0x03;
                buf[r + 2] = 0x03;
                OSIncrementAtomic(&gPatchedCount);
                IOLog("CSR8510USBConfig: patched bluetoothd FoundBluetoothInterfaces alt 6->3 (off1=%zu off2=%zu)\n",
                      p, r);
                break;
            }
        }
    }
}

static void pluginStart()
{
    SYSLOG(MODULE_SHORT, "start");
    if (getKernelVersion() < KernelVersion::Monterey)
        return;

    lilu.onPatcherLoadForce([](void *, KernelPatcher &patcher) {
        KernelPatcher::RouteRequest csRoute = KernelPatcher::RouteRequest(
            "_cs_validate_page", patched_cs_validate_page, orig_cs_validate);
        if (!patcher.routeMultipleLong(KernelPatcher::KernelID, &csRoute, 1))
            SYSLOG(MODULE_SHORT, "failed to route cs validation pages");
    });
}

static const char *bootargOff[]   { "-csr8510off" };
static const char *bootargDebug[] { "-csr8510dbg" };
static const char *bootargBeta[]  { "-csr8510beta" };

PluginConfiguration ADDPR(config) {
    xStringify(PRODUCT_NAME),
    parseModuleVersion(xStringify(MODULE_VERSION)),
    LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
    bootargOff,
    arrsize(bootargOff),
    bootargDebug,
    arrsize(bootargDebug),
    bootargBeta,
    arrsize(bootargBeta),
    KernelVersion::Monterey,
    KernelVersion::Tahoe,
    pluginStart
};
