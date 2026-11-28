/*
 * IO80211Ventura.h — Classic IO80211Family declarations for macOS 13 Ventura (Darwin 22)
 *
 * macOS 13.x Ventura uses the classic IO80211Controller (subclass of
 * IOEthernetController) and IO80211Interface (subclass of IOEthernetInterface)
 * from com.apple.iokit.IO80211Family, rather than the Skywalk
 * IO80211InfraProtocol introduced in macOS 14+.
 *
 * Dual-mode header:
 *   1. When Acidanthera MacKernelSDK headers (<IOKit/80211/...>) are available
 *      in the include path (default in build_ventura.sh), this header includes
 *      them directly and supplements any missing Ventura request/event macros.
 *   2. When built standalone (or with -DRTL_VENTURA_STANDALONE_HEADERS=1), it
 *      provides self-contained C++ declarations for IO80211Controller,
 *      IO80211Interface, IO80211WorkLoop, APPLE80211_IOC_* request codes, and
 *      apple80211_* structures.
 *
 * VTABLE VERIFICATION NOTE (Real macOS 13.7 Hardware):
 *   Apple's private IO80211Family kext occasionally adds or shifts virtual
 *   methods across minor macOS releases. Before trusting a build on a live
 *   Ventura 13.7 machine, verify on that machine:
 *     1. OSMetaClass sizes/superclasses (also logged by RTL8188VenturaController
 *        to IORegistry property "RTLAirVenturaFingerprint"):
 *          - IO80211Controller  (super: IOEthernetController)
 *          - IO80211Interface   (super: IOEthernetInterface)
 *          - IO80211WorkLoop    (super: IOWorkLoop)
 *     2. Vtable slots on /System/Library/Extensions/IO80211Family.kext/
 *        Contents/MacOS/IO80211Family (or kernelcache) via:
 *          nm -gU ... | c++filt | grep IO80211Controller
 *        Confirming apple80211Request, createWorkLoop, getWorkLoop,
 *        createInterface, configureInterface, and IO80211Interface::postMessage.
 *     3. Full Ventura software AWDL requires IO80211P2PInterface vtable matching,
 *        which is NOT implemented in this kext (experimental Ch6 monitor only;
 *        macOS 14/15/26 Skywalk RTL88AirLayer.kext provides full awdl0).
 *
 * Copyright (c) 2026 DrogaBox / RTL8188EUS-Native-macOS — GPL-2.0
 */
#ifndef _IO80211_VENTURA_H
#define _IO80211_VENTURA_H

#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/network/IOEthernetController.h>
#include <IOKit/network/IOEthernetInterface.h>
#include <IOKit/network/IOGatedOutputQueue.h>
#include <IOKit/network/IONetworkMedium.h>
#include <sys/ioctl.h>
#include <net/ethernet.h>
#include <stdint.h>

#if !defined(RTL_VENTURA_STANDALONE_HEADERS) && \
    __has_include(<IOKit/80211/IO80211Controller.h>) && \
    __has_include(<IOKit/80211/IO80211Interface.h>) && \
    __has_include(<IOKit/80211/apple80211_ioctl.h>)

#define RTL_USING_MACKERNELSDK_80211 1
#include <Availability.h>
#ifndef __IO80211_TARGET
#ifdef __MAC_13_0
#define __IO80211_TARGET __MAC_13_0
#elif defined(__MAC_12_0)
#define __IO80211_TARGET __MAC_12_0
#else
#define __IO80211_TARGET __MAC_11_0
#endif
#endif
#include <IOKit/80211/apple80211_var.h>
#include <IOKit/80211/apple80211_ioctl.h>
class IO80211FlowQueue;
#include <IOKit/80211/IO80211Interface.h>
#include <IOKit/80211/IO80211Controller.h>
#if __has_include(<IOKit/80211/IO80211WorkLoop.h>)
#include <IOKit/80211/IO80211WorkLoop.h>
#endif

#else /* Standalone fallback declarations for Ventura Darwin 22 */

#define RTL_USING_MACKERNELSDK_80211 0

/* ---- Apple 802.11 constants ---- */
#define APPLE80211_VERSION                1
#define APPLE80211_MAX_SSID_LEN           32
#define APPLE80211_MAX_RADIO              4
#define APPLE80211_MAX_CHANNELS           64
#define APPLE80211_MAX_RATES              15
#define APPLE80211_MAX_CC_LEN             3
#define APPLE80211_MAX_VERSION_LEN        384
#define APPLE80211_MAX_RSN_IE_LEN         257
#define APPLE80211_KEY_RSC_LEN            8
#define APPLE80211_KEY_BUFF_LEN           64
#define APPLE80211_CAPA_BYTES             24

/* Channel flags (apple80211_channel.flags) */
#define APPLE80211_C_FLAG_NONE            0x00000000
#define APPLE80211_C_FLAG_10MHZ           0x00000001
#define APPLE80211_C_FLAG_20MHZ           0x00000002
#define APPLE80211_C_FLAG_40MHZ           0x00000004
#define APPLE80211_C_FLAG_2GHZ            0x00000008
#define APPLE80211_C_FLAG_5GHZ            0x00000010
#define APPLE80211_C_FLAG_IBSS            0x00000020
#define APPLE80211_C_FLAG_HOST_AP         0x00000040
#define APPLE80211_C_FLAG_ACTIVE          0x00000080
#define APPLE80211_C_FLAG_DFS             0x00000100
#define APPLE80211_C_FLAG_EXT_ABV         0x00000200
#define APPLE80211_C_FLAG_80MHZ           0x00000400

/* PHY modes */
enum apple80211_phymode {
    APPLE80211_MODE_UNKNOWN = 0x0000,
    APPLE80211_MODE_AUTO    = 0x0001,
    APPLE80211_MODE_11A     = 0x0002,
    APPLE80211_MODE_11B     = 0x0004,
    APPLE80211_MODE_11G     = 0x0008,
    APPLE80211_MODE_11N     = 0x0010,
    APPLE80211_MODE_11AC    = 0x0020
};

/* Operating modes */
enum apple80211_opmode {
    APPLE80211_M_NONE    = 0x00,
    APPLE80211_M_STA     = 0x01,
    APPLE80211_M_IBSS    = 0x02,
    APPLE80211_M_AHDEMO  = 0x04,
    APPLE80211_M_HOSTAP  = 0x08,
    APPLE80211_M_MONITOR = 0x10
};

/* AP modes (apple80211_assoc_data.ad_mode) */
enum apple80211_apmode {
    APPLE80211_AP_MODE_UNKNOWN = 0,
    APPLE80211_AP_MODE_IBSS    = 1,
    APPLE80211_AP_MODE_INFRA   = 2,
    APPLE80211_AP_MODE_ANY     = 3
};

/* Link / association states */
enum apple80211_state {
    APPLE80211_S_INIT  = 0,
    APPLE80211_S_SCAN  = 1,
    APPLE80211_S_AUTH  = 2,
    APPLE80211_S_ASSOC = 3,
    APPLE80211_S_RUN   = 4
};

/* Authentication types */
enum apple80211_authtype_lower {
    APPLE80211_AUTHTYPE_OPEN       = 0x01,
    APPLE80211_AUTHTYPE_SHARED     = 0x02,
    APPLE80211_AUTHTYPE_CISCO_LEAP = 0x04,
    APPLE80211_AUTHTYPE_8021X      = 0x08
};

enum apple80211_authtype_upper {
    APPLE80211_AUTHTYPE_NONE     = 0x0000,
    APPLE80211_AUTHTYPE_WPA      = 0x0001,
    APPLE80211_AUTHTYPE_WPA_PSK  = 0x0002,
    APPLE80211_AUTHTYPE_WPA2     = 0x0004,
    APPLE80211_AUTHTYPE_WPA2_PSK = 0x0008,
    APPLE80211_AUTHTYPE_LEAP     = 0x0010,
    APPLE80211_AUTHTYPE_WPA_8021X = 0x0020,
    APPLE80211_AUTHTYPE_WPS      = 0x0040,
    APPLE80211_AUTHTYPE_WPA3_SAE = 0x1000
};

/* Scan types */
enum apple80211_scan_type {
    APPLE80211_SCAN_TYPE_NONE    = 0,
    APPLE80211_SCAN_TYPE_ACTIVE  = 1,
    APPLE80211_SCAN_TYPE_PASSIVE = 2,
    APPLE80211_SCAN_TYPE_FAST    = 3
};

/* Units */
enum apple80211_unit {
    APPLE80211_UNIT_DBM     = 0,
    APPLE80211_UNIT_PERCENT = 1,
    APPLE80211_UNIT_MW      = 2
};

/* Cipher types */
enum apple80211_cipher_type {
    APPLE80211_CIPHER_NONE     = 0,
    APPLE80211_CIPHER_WEP_40   = 1,
    APPLE80211_CIPHER_WEP_104  = 2,
    APPLE80211_CIPHER_TKIP     = 3,
    APPLE80211_CIPHER_AES_OCB  = 4,
    APPLE80211_CIPHER_AES_CCM  = 5,
    APPLE80211_CIPHER_PMK      = 6,
    APPLE80211_CIPHER_PMKSA    = 7
};

/* Key flags */
#define APPLE80211_KEY_FLAG_UNICAST   0x01
#define APPLE80211_KEY_FLAG_MULTICAST 0x02
#define APPLE80211_KEY_FLAG_TX        0x04
#define APPLE80211_KEY_FLAG_RX        0x08

/* Capability bit indices */
enum apple80211_capabilities {
    APPLE80211_CAP_WEP            = 0,
    APPLE80211_CAP_TKIP           = 1,
    APPLE80211_CAP_AES            = 2,
    APPLE80211_CAP_AES_CCM        = 3,
    APPLE80211_CAP_CKIP           = 4,
    APPLE80211_CAP_IBSS           = 5,
    APPLE80211_CAP_PMGT           = 6,
    APPLE80211_CAP_HOSTAP         = 7,
    APPLE80211_CAP_TXPMGT         = 8,
    APPLE80211_CAP_SHSLOT         = 9,
    APPLE80211_CAP_SHPREAMBLE     = 10,
    APPLE80211_CAP_MONITOR        = 11,
    APPLE80211_CAP_TKIPMIC        = 12,
    APPLE80211_CAP_WPA1           = 13,
    APPLE80211_CAP_WPA2           = 14,
    APPLE80211_CAP_WPA            = 15,
    APPLE80211_CAP_BURST          = 16,
    APPLE80211_CAP_WME            = 17,
    APPLE80211_CAP_SHORT_GI_40MHZ = 18,
    APPLE80211_CAP_SHORT_GI_20MHZ = 19,
    APPLE80211_CAP_WOW            = 20,
    APPLE80211_CAP_TSN            = 21
};

/* IOCTL directions and request wrapper */
struct apple80211req {
    char      req_if_name[16];
    uint32_t  req_type;
    uint32_t  req_val;
    uint32_t  req_len;
    void     *req_data;
};

#ifndef SIOCSA80211
#define SIOCSA80211 _IOW('i', 200, struct apple80211req)
#endif
#ifndef SIOCGA80211
#define SIOCGA80211 _IOWR('i', 201, struct apple80211req)
#endif

/* IOCTL request codes (APPLE80211_IOC_*) */
enum {
    APPLE80211_IOC_SSID                    = 1,
    APPLE80211_IOC_AUTH_TYPE               = 2,
    APPLE80211_IOC_CIPHER_KEY              = 3,
    APPLE80211_IOC_CHANNEL                 = 4,
    APPLE80211_IOC_POWERSAVE               = 5,
    APPLE80211_IOC_PROTMODE                = 6,
    APPLE80211_IOC_TXPOWER                 = 7,
    APPLE80211_IOC_RATE                    = 8,
    APPLE80211_IOC_BSSID                   = 9,
    APPLE80211_IOC_SCAN_REQ                = 10,
    APPLE80211_IOC_SCAN_RESULT             = 11,
    APPLE80211_IOC_CARD_CAPABILITIES       = 12,
    APPLE80211_IOC_STATE                   = 13,
    APPLE80211_IOC_PHY_MODE                = 14,
    APPLE80211_IOC_OP_MODE                 = 15,
    APPLE80211_IOC_RSSI                    = 16,
    APPLE80211_IOC_NOISE                   = 17,
    APPLE80211_IOC_INT_MIT                 = 18,
    APPLE80211_IOC_POWER                   = 19,
    APPLE80211_IOC_ASSOCIATE               = 20,
    APPLE80211_IOC_ASSOCIATE_RESULT        = 21,
    APPLE80211_IOC_DISASSOCIATE            = 22,
    APPLE80211_IOC_STATUS_DEV_NAME         = 23,
    APPLE80211_IOC_IBSS_MODE               = 24,
    APPLE80211_IOC_HOST_AP_MODE            = 25,
    APPLE80211_IOC_AP_MODE                 = 26,
    APPLE80211_IOC_SUPPORTED_CHANNELS      = 27,
    APPLE80211_IOC_DEAUTH                  = 29,
    APPLE80211_IOC_RATE_SET                = 32,
    APPLE80211_IOC_TX_ANTENNA              = 37,
    APPLE80211_IOC_ANTENNA_DIVERSITY       = 39,
    APPLE80211_IOC_ROM                     = 40,
    APPLE80211_IOC_STATION_LIST            = 42,
    APPLE80211_IOC_DRIVER_VERSION          = 43,
    APPLE80211_IOC_HARDWARE_VERSION        = 44,
    APPLE80211_IOC_RSN_IE                  = 46,
    APPLE80211_IOC_COUNTRY_CODE            = 51,
    APPLE80211_IOC_MCS                     = 57,
    APPLE80211_IOC_WOW_PARAMETERS          = 69,
    APPLE80211_IOC_WOW_ENABLED             = 70,
    APPLE80211_IOC_SCAN_REQ_MULTIPLE       = 86,
    APPLE80211_IOC_VIRTUAL_IF_CREATE       = 94,
    APPLE80211_IOC_VIRTUAL_IF_DELETE       = 95,
    APPLE80211_IOC_HT_CAPABILITY           = 154,
    APPLE80211_IOC_LINK_CHANGED_EVENT_DATA = 156,
    APPLE80211_IOC_HW_SUPPORTED_CHANNELS   = 254
};

/* Driver -> IO80211Interface::postMessage event codes */
enum {
    APPLE80211_M_POWER_CHANGED        = 1,
    APPLE80211_M_SSID_CHANGED         = 2,
    APPLE80211_M_BSSID_CHANGED        = 3,
    APPLE80211_M_LINK_CHANGED         = 4,
    APPLE80211_M_MIC_ERROR_UCAST      = 5,
    APPLE80211_M_MIC_ERROR_MCAST      = 6,
    APPLE80211_M_INT_MIT_CHANGED      = 7,
    APPLE80211_M_ASSOC_DONE           = 9,
    APPLE80211_M_SCAN_DONE            = 10,
    APPLE80211_M_COUNTRY_CODE_CHANGED = 11,
    APPLE80211_M_RSN_HANDSHAKE_DONE   = 20,
    APPLE80211_M_DEAUTH_RECEIVED      = 32
};

/* ---- Apple 802.11 data structures ---- */

struct apple80211_channel {
    uint32_t version;
    uint32_t channel;
    uint32_t flags;
};

struct apple80211_rate {
    uint32_t version;
    uint32_t rate;
    uint32_t flags;
};

struct apple80211_power_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t power_state[APPLE80211_MAX_RADIO];
};

struct apple80211_ssid_data {
    uint32_t version;
    uint32_t ssid_len;
    uint8_t  ssid_bytes[APPLE80211_MAX_SSID_LEN];
};

struct apple80211_bssid_data {
    uint32_t          version;
    struct ether_addr bssid;
};

struct apple80211_channel_data {
    uint32_t                  version;
    struct apple80211_channel channel;
};

struct apple80211_state_data {
    uint32_t version;
    uint32_t state;
};

struct apple80211_opmode_data {
    uint32_t version;
    uint32_t op_mode;
};

struct apple80211_authtype_data {
    uint32_t version;
    uint32_t authtype_lower;
    uint32_t authtype_upper;
};

struct apple80211_phymode_data {
    uint32_t version;
    uint32_t phy_mode;
    uint32_t active_phy_mode;
};

struct apple80211_sup_channel_data {
    uint32_t                  version;
    uint32_t                  num_channels;
    struct apple80211_channel supported_channels[APPLE80211_MAX_CHANNELS];
};

struct apple80211_capability_data {
    uint32_t version;
    uint8_t  capabilities[APPLE80211_CAPA_BYTES];
};

struct apple80211_country_code_data {
    uint32_t version;
    uint8_t  cc[APPLE80211_MAX_CC_LEN];
};

struct apple80211_rssi_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t rssi_unit;
    int32_t  rssi[APPLE80211_MAX_RADIO];
    int32_t  aggregate_rssi;
    int32_t  rssi_ext[APPLE80211_MAX_RADIO];
    int32_t  aggregate_rssi_ext;
};

struct apple80211_noise_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t noise_unit;
    int32_t  noise[APPLE80211_MAX_RADIO];
    int32_t  aggregate_noise;
    int32_t  noise_ext[APPLE80211_MAX_RADIO];
    int32_t  aggregate_noise_ext;
};

struct apple80211_rate_data {
    uint32_t version;
    uint32_t num_radios;
    uint32_t rate[APPLE80211_MAX_RADIO];
};

struct apple80211_rate_set_data {
    uint32_t               version;
    uint16_t               num_rates;
    struct apple80211_rate rates[APPLE80211_MAX_RATES];
};

struct apple80211_mcs_data {
    uint32_t version;
    uint32_t index;
};

struct apple80211_ht_capability {
    uint32_t version;
    uint8_t  hc_id;
    uint8_t  hc_len;
    uint16_t hc_cap;
    uint8_t  hc_ampdu_params;
    uint8_t  hc_mcsset[16];
    uint16_t hc_extcap;
    uint32_t hc_txbf;
    uint8_t  hc_antsel;
} __attribute__((packed));

struct apple80211_txpower_data {
    uint32_t version;
    uint32_t txpower_unit;
    int32_t  txpower;
};

struct apple80211_version_data {
    uint32_t version;
    uint16_t string_len;
    char     string[APPLE80211_MAX_VERSION_LEN];
};

struct apple80211_scan_data {
    uint32_t                  version;
    uint32_t                  bss_type;
    struct ether_addr         bssid;
    uint32_t                  ssid_len;
    uint8_t                   ssid[APPLE80211_MAX_SSID_LEN];
    uint32_t                  scan_type;
    uint32_t                  phy_mode;
    uint16_t                  dwell_time;
    uint32_t                  rest_time;
    uint32_t                  num_channels;
    struct apple80211_channel channels[APPLE80211_MAX_CHANNELS];
};

struct apple80211_scan_multiple_data {
    uint32_t                  version;
    uint32_t                  ap_ssid_count;
    struct apple80211_ssid_data ssids[10];
    uint32_t                  scan_type;
    uint32_t                  phy_mode;
    uint16_t                  dwell_time;
    uint32_t                  rest_time;
    uint32_t                  num_channels;
    struct apple80211_channel channels[APPLE80211_MAX_CHANNELS];
};

struct apple80211_scan_result {
    uint32_t                  version;
    struct apple80211_channel asr_channel;
    int16_t                   asr_noise;
    int16_t                   asr_rssi;
    uint16_t                  asr_beacon_int;
    uint16_t                  asr_cap;
    uint8_t                   asr_bssid[6];
    uint8_t                   asr_nrates;
    uint32_t                  asr_rates[APPLE80211_MAX_RATES];
    uint8_t                   asr_ssid_len;
    uint8_t                   asr_ssid[APPLE80211_MAX_SSID_LEN];
    uint32_t                  asr_age;
    uint16_t                  asr_unk;
    uint16_t                  asr_ie_len;
    void                     *asr_ie_data;
};

struct apple80211_key {
    uint32_t          version;
    uint32_t          key_len;
    uint32_t          key_cipher_type;
    uint32_t          key_rsc_len;
    uint8_t           key_rsc[APPLE80211_KEY_RSC_LEN];
    uint32_t          key_flags;
    uint32_t          key_index;
    uint8_t           key[APPLE80211_KEY_BUFF_LEN];
    struct ether_addr key_ea;
};

struct apple80211_assoc_data {
    uint32_t              version;
    uint16_t              ad_mode;
    uint16_t              ad_auth_lower;
    uint16_t              ad_auth_upper;
    uint32_t              ad_ssid_len;
    uint8_t               ad_ssid[APPLE80211_MAX_SSID_LEN];
    struct ether_addr     ad_bssid;
    struct apple80211_key ad_key;
    uint16_t              ad_rsn_ie_len;
    uint8_t               ad_rsn_ie[APPLE80211_MAX_RSN_IE_LEN];
    uint8_t               ad_flags;
};

struct apple80211_link_changed_event_data {
    bool     isLinkDown;
    uint32_t rssi;
    uint16_t snr;
    uint16_t nf;
    char     cca;
    bool     voluntary;
    uint32_t reason;
};

enum IO80211CountryCodeOp {
    kIO80211CountryCodeReset
};

enum IO80211FeatureCode {
    kIO80211Feature80211n = 1
};

/* ---- Classic IO80211Family C++ classes (Darwin 22 / Ventura) ---- */

enum IO80211LinkState {
    kIO80211NetworkLinkUndefined = 0,
    kIO80211NetworkLinkDown      = 1,
    kIO80211NetworkLinkUp        = 2
};

class IO80211WorkLoop : public IOWorkLoop {
    OSDeclareDefaultStructors(IO80211WorkLoop)
public:
    static IO80211WorkLoop *workLoop();
};

class IO80211Controller;
class IO80211VirtualInterface;
struct apple80211_debug_command;

class IO80211Interface : public IOEthernetInterface {
    OSDeclareDefaultStructors(IO80211Interface)
public:
    virtual void free() override;
    virtual bool init(IONetworkController *controller) override;
    virtual SInt32 performCommand(IONetworkController *controller,
                                  unsigned long cmd, void *arg0, void *arg1) override;
    virtual bool postMessage(unsigned int messageType, void *data = nullptr,
                             unsigned long dataSize = 0);
    virtual bool setLinkState(IO80211LinkState linkState, UInt32 reason = 0);
    virtual const char *stringFromReturn(IOReturn rtn) override;
    virtual int errnoFromReturn(IOReturn rtn) override;
};

class IO80211Controller : public IOEthernetController {
    OSDeclareAbstractStructors(IO80211Controller)
public:
    virtual bool start(IOService *provider) override;
    virtual void stop(IOService *provider) override;
    virtual void free() override;
    virtual bool createWorkLoop() override;
    virtual IOWorkLoop *getWorkLoop() const override;
    virtual IONetworkInterface *createInterface() override;
    virtual bool configureInterface(IONetworkInterface *interface) override;
    virtual IO80211Interface *getNetworkInterface();
    virtual SInt32 apple80211Request(UInt32 request_type, int request_number,
                                     IO80211Interface *interface, void *data) = 0;
    virtual SInt32 apple80211VirtualRequest(UInt32 request_type, int request_number,
                                            IO80211VirtualInterface *interface, void *data);
    virtual SInt32 stopDMA() = 0;
    virtual UInt32 hardwareOutputQueueDepth(IO80211Interface *interface) = 0;
    virtual SInt32 performCountryCodeOperation(IO80211Interface *interface, IO80211CountryCodeOp op) = 0;
    virtual SInt32 enableFeature(IO80211FeatureCode code, void *data) = 0;
};

#endif /* MacKernelSDK vs standalone */

/* ---- Supplemental defines shared across both header modes ---- */
#ifndef APPLE80211_IOC_LOCALE
#define APPLE80211_IOC_LOCALE 28
#endif
#ifndef APPLE80211_IOC_ASSOCIATE_RESULT
#define APPLE80211_IOC_ASSOCIATE_RESULT 21
#endif
#ifndef APPLE80211_IOC_STA_DISASSOCIATE
#define APPLE80211_IOC_STA_DISASSOCIATE 75
#endif
#ifndef APPLE80211_IOC_SCAN_REQ_MULTIPLE
#define APPLE80211_IOC_SCAN_REQ_MULTIPLE 86
#endif
#ifndef APPLE80211_IOC_SCANCACHE_CLEAR
#define APPLE80211_IOC_SCANCACHE_CLEAR 90
#endif
#ifndef APPLE80211_IOC_LINK_CHANGED_EVENT_DATA
#define APPLE80211_IOC_LINK_CHANGED_EVENT_DATA 156
#endif
#ifndef APPLE80211_IOC_HW_SUPPORTED_CHANNELS
#define APPLE80211_IOC_HW_SUPPORTED_CHANNELS 254
#endif
#ifndef APPLE80211_LOCALE_FCC
#define APPLE80211_LOCALE_FCC 1
#endif
#ifndef APPLE80211_RESULT_SUCCESS
#define APPLE80211_RESULT_SUCCESS 0
#endif
#ifndef APPLE80211_C_FLAG_80MHZ
#define APPLE80211_C_FLAG_80MHZ 0x00000400
#endif
#ifndef APPLE80211_AUTHTYPE_WPA3_SAE
#define APPLE80211_AUTHTYPE_WPA3_SAE 0x1000
#endif

/*
 * macOS 12+ / Ventura (IO80211FamilyLegacy 1200.12.2b1) apple80211_scan_result
 * layout: 140-byte fixed header + 1024-byte inline IE buffer = 1164 bytes.
 * Acidanthera's MacKernelSDK still declares the pre-Monterey pointer layout,
 * so we define the exact 1164-byte packed struct used by Ventura airportd.
 */
struct rtl_ventura_scan_result {
    uint32_t                  version;
    struct apple80211_channel asr_channel;
    int16_t                   asr_unk;
    int16_t                   asr_noise;
    int16_t                   asr_snr;
    int16_t                   asr_rssi;
    int16_t                   asr_beacon_int;
    int16_t                   asr_cap;
    uint8_t                   asr_bssid[6];
    uint8_t                   asr_nrates;
    uint8_t                   asr_nr_unk;
    uint32_t                  asr_rates[APPLE80211_MAX_RATES];
    uint8_t                   asr_ssid_len;
    uint8_t                   asr_ssid[APPLE80211_MAX_SSID_LEN];
    int16_t                   unk;
    uint8_t                   unk2;
    uint32_t                  asr_age;
    uint16_t                  unk3;
    int16_t                   asr_ie_len;
    uint8_t                   asr_ie_data[1024];
} __attribute__((packed));

static_assert(sizeof(struct rtl_ventura_scan_result) == 1164,
              "rtl_ventura_scan_result must be 1164 bytes for macOS 13 Ventura");
static_assert(__offsetof(struct rtl_ventura_scan_result, asr_ie_data) == 0x8C,
              "rtl_ventura_scan_result::asr_ie_data must start at offset 0x8C");

struct rtl_ventura_locale_data {
    uint32_t version;
    uint32_t locale;
};

struct rtl_ventura_assoc_result_data {
    uint32_t version;
    uint32_t result;
};

#endif /* _IO80211_VENTURA_H */
