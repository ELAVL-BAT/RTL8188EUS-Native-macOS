// SPDX-License-Identifier: GPL-2.0-only
/*
 * CSR8510USBConfig.cpp — USB config + Lilu bluetoothd patch for CSR8510 A10 (0A12:0001)
 * on macOS 12+ (specifically bcdDevice 0x0134 clones with only alt settings 0..2).
 *
 * 1. CSR8510USBConfig (IOUSBHostDevice match): calls setConfiguration(bConfigurationValue, true)
 *    if unconfigured, then immediately closes its open session so bluetoothd (bm3_usb) can open
 *    the spawned IOUSBHostInterface nodes via USBDeviceOpenSeize.
 * 2. CSR8510LiluHost (IOResources match) + Lilu _cs_validate_page hook:
 *    Patch 1: Patches bluetoothd's FoundBluetoothInterfaces() Isoch alternate-setting loop bound
 *    from 6 or 7 (Tahoe 26.7.5) down to 1 (alt=0 only), allowing macOS bluetoothd to accept genuine
 *    & clone 0A12:0001 dongles without activating Isoch alt 1/2 before HCI_Reset.
 *    Patch 2: Makes initCmdReadLocalExtendedFeaturesCB() treat HCI_Read_Local_Extended_Features
 *    errors (0x01 Unknown HCI Command on BT 2.0 + EDR BlueCore4-ROM clones) as non-fatal (status=0)
 *    so bluetoothd completes HCI initialization instead of restarting in a loop.
 *    Patch 3: Patches OI_HciIfc_SendCommand_USB() DeviceRequestAsync bmRequestType from 0x21
 *    (Class|Interface) to 0x20 (Class|Device), matching BT Core Spec Vol 4 Part B §2.2 so
 *    BlueCore4-ROM 0A12:0001 (bcdDevice 0x0134) does not stall endpoint 0 with 0xe00002d6 timeouts.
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
static volatile SInt32 gPatchedExtFeatCount = 0;
static volatile SInt32 gPatchedCmdReqCount = 0;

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
        if (buf[p] != 0x83 || (buf[p + 1] & 0xF8) != 0xF8 ||
            (buf[p + 2] != 0x06 && buf[p + 2] != 0x07))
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
                const uint8_t oldBound = buf[p + 2];
                buf[p + 2] = 0x01;
                buf[r + 2] = 0x01;
                OSIncrementAtomic(&gPatchedCount);
                IOLog("CSR8510USBConfig: patched bluetoothd FoundBluetoothInterfaces alt %u->1 (off1=%zu off2=%zu)\n",
                      oldBound, p, r);
                break;
            }
        }
    }

    /* Patch 2: initCmdReadLocalExtendedFeaturesCB error -> non-fatal (0) for BT 2.0 controllers.
     * Pattern (37 bytes, disambiguated from initCmdReadStoreLinkKeysCB on the same 4 KB page):
     *   48 8D 35 ?? ?? ?? ??   leaq "initCmdReadLocalExtendedFeaturesCB"(%rip), %rsi
     *   89 DF                  movl %ebx, %edi          --> 31 FF (xorl %edi, %edi)
     *   E8 ?? ?? ?? ??         callq initCmdNext
     *   48 8B 05 ?? ?? ?? ??   movq __stack_chk_guard@GOTPCREL(%rip), %rax
     *   48 8B 00               movq (%rax), %rax
     *   48 3B 45 D8            cmpq -0x28(%rbp), %rax
     *   75 0D                  jne +0xd (__stack_chk_fail)
     *   48 83 C4 20            addq $0x20, %rsp
     *   5B                     popq %rbx
     *   41 5C                  popq %r12
     */
    for (size_t p = 0; p + 37 <= pageBytes; p++) {
        if (buf[p] == 0x48 && buf[p + 1] == 0x8D && buf[p + 2] == 0x35 &&
            buf[p + 7] == 0x89 && buf[p + 8] == 0xDF && buf[p + 9] == 0xE8 &&
            buf[p + 14] == 0x48 && buf[p + 15] == 0x8B && buf[p + 16] == 0x05 &&
            buf[p + 21] == 0x48 && buf[p + 22] == 0x8B && buf[p + 23] == 0x00 &&
            buf[p + 24] == 0x48 && buf[p + 25] == 0x3B && buf[p + 26] == 0x45 &&
            buf[p + 27] == 0xD8 && buf[p + 28] == 0x75 && buf[p + 29] == 0x0D &&
            buf[p + 30] == 0x48 && buf[p + 31] == 0x83 && buf[p + 32] == 0xC4 &&
            buf[p + 33] == 0x20 && buf[p + 34] == 0x5B && buf[p + 35] == 0x41 &&
            buf[p + 36] == 0x5C) {
            buf[p + 7] = 0x31;
            buf[p + 8] = 0xFF;
            OSIncrementAtomic(&gPatchedExtFeatCount);
            IOLog("CSR8510USBConfig: patched bluetoothd initCmdReadLocalExtendedFeaturesCB (off=%zu)\n", p);
            break;
        }
    }

    /* Patch 3: OI_HciIfc_SendCommand_USB() DeviceRequestAsync bmRequestType 0x21 -> 0x20.
     * Exact 37-byte sequence within one 4 KB page (0x1000e9fd6..0x1000e9ffb on Tahoe 26.7.5). */
    static const uint8_t kHciCmdReqPat[37] = {
        0x48, 0xC7, 0x46, 0x10, 0x00, 0x00, 0x00, 0x00, /* movq $0, 16(%rsi) */
        0xC6, 0x06, 0x21,                               /* movb $0x21, (%rsi) -> 0x20 */
        0x41, 0x0F, 0xB7, 0x46, 0x18,                   /* movzwl 24(%r14), %eax */
        0x66, 0x89, 0x46, 0x06,                         /* movw %ax, 6(%rsi) */
        0x49, 0x8B, 0x46, 0x10,                         /* movq 16(%r14), %rax */
        0x48, 0x89, 0x46, 0x08,                         /* movq %rax, 8(%rsi) */
        0x41, 0x0F, 0xB6, 0x47, 0x18,                   /* movzbl 24(%r15), %eax */
        0x66, 0x89, 0x46, 0x04                          /* movw %ax, 4(%rsi) */
    };
    for (size_t p = 0; p + sizeof(kHciCmdReqPat) <= pageBytes; p++) {
        if (memcmp(buf + p, kHciCmdReqPat, sizeof(kHciCmdReqPat)) == 0) {
            buf[p + 10] = 0x20;
            OSIncrementAtomic(&gPatchedCmdReqCount);
            IOLog("CSR8510USBConfig: patched bluetoothd HCI cmd bmRequestType 0x21->0x20 (off=%zu)\n", p);
            break;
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
