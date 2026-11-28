// SPDX-License-Identifier: GPL-2.0-only
/*
 * CSR8510USBConfig.cpp — Minimal USB configuration helper for CSR8510 A10 (0A12:0001)
 * on macOS 12+ where AppleUSBHostCompositeDevice does not match bDeviceClass 0xE0
 * and CSRBluetoothHostControllerUSBTransport no longer configures the USB device.
 *
 * Calls IOUSBHostDevice::setConfiguration(bConfigurationValue, true) if unconfigured,
 * then immediately closes its open session so bluetoothd (bm3_usb) can open the
 * spawned IOUSBHostInterface nodes exclusively.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/usb/IOUSBHostDevice.h>
#include <IOKit/usb/StandardUSB.h>

class CSR8510USBConfig : public IOService {
    OSDeclareDefaultStructors(CSR8510USBConfig)
public:
    bool start(IOService *provider) override;
};

#define super IOService
OSDefineMetaClassAndStructors(CSR8510USBConfig, IOService)

bool CSR8510USBConfig::start(IOService *provider)
{
    if (!super::start(provider))
        return false;

    IOUSBHostDevice *dev = OSDynamicCast(IOUSBHostDevice, provider);
    if (!dev)
        return false;

    /* Spoof internal controller product name so macOS 12+ bluetoothd takes the
     * gUseInternalController path in GetProductAndVendorID(), bypassing
     * FoundBluetoothInterfaces()'s alt 0..5 check (clone 0A12:0001 bcdDevice 0x0134
     * only exposes Interface 1 alt settings 0..2). */
    dev->setProperty("USB Product Name", "Bluetooth USB Host Controller");
    if (!dev->getProperty("USB Vendor Name"))
        dev->setProperty("USB Vendor Name", "Cambridge Silicon Radio");

    if (dev->getConfigurationDescriptor() != nullptr) {
        IOLog("CSR8510USBConfig: 0x0A12:0x0001 already configured (USB Product Name set)\n");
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

    IOLog("CSR8510USBConfig: configured CSR8510 (config=%u, USB Product Name set) and published interfaces\n", cfgVal);
    registerService();
    return true;
}
