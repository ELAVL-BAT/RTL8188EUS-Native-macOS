/*
 * RTL8188VenturaController.hpp — Classic IO80211Controller driver for macOS 13 Ventura
 *
 * Subclasses classic IO80211Controller (com.apple.iokit.IO80211Family) and
 * attaches to RTWUSBController via RTLRadioABI.h (ABI-2, callPlatformFunction).
 * Only activates when boot-arg rtlair >= 2 and Darwin major == 22 (macOS 13).
 *
 * Copyright (c) 2026 DrogaBox / RTL8188EUS-Native-macOS — GPL-2.0
 */
#ifndef _RTL8188_VENTURA_CONTROLLER_HPP
#define _RTL8188_VENTURA_CONTROLLER_HPP

#include "IO80211Ventura.h"
#include "RTLRadioABI.h"
#include <IOKit/IOLocks.h>
#include <kern/thread_call.h>
#include <sys/kpi_mbuf.h>

class RTL8188VenturaController : public IO80211Controller {
    OSDeclareDefaultStructors(RTL8188VenturaController)

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    IOReturn enable(IONetworkInterface *netif) override;
    IOReturn disable(IONetworkInterface *netif) override;
    IOReturn getHardwareAddress(IOEthernetAddress *addr) override;
    UInt32 outputPacket(mbuf_t m, void *param) override;
    UInt32 getFeatures() const override;
    IOReturn getPacketFilters(const OSSymbol *group, UInt32 *filters) const override;
    IOReturn setMulticastMode(bool active) override;
    IOReturn setMulticastList(IOEthernetAddress *addrs, UInt32 count) override;
    IOReturn setPromiscuousMode(bool active) override;
    IOOutputQueue *createOutputQueue() override;
    bool configureInterface(IONetworkInterface *netif) override;

    SInt32 apple80211Request(UInt32 request_type, int request_number,
                             IO80211Interface *interface, void *data) override;
    SInt32 stopDMA() override;
    UInt32 hardwareOutputQueueDepth(IO80211Interface *interface) override;
    SInt32 performCountryCodeOperation(IO80211Interface *interface, IO80211CountryCodeOp op) override;
    SInt32 enableFeature(IO80211FeatureCode code, void *data) override;

private:
    enum Phase {
        kIdle    = 0,
        kJoining = 1,
        kLinked  = 2
    };

    enum {
        kScanMax        = 64,
        kScanReqMax     = 64,
        kRxQueueMax     = 512,
        kTxQueueCap     = 256
    };

    /* Provider & interface */
    IOService        *_radio;
    IO80211Interface *_netif;
    OSDictionary     *_mediumDict;
    IONetworkMedium  *_medium;
    const OSSymbol   *_symTx;
    const OSSymbol   *_symTx80211;

    /* Identity & activation state */
    uint8_t           _mac[6];
    uint32_t          _armed;
    uint32_t          _power;
    bool              _enabled;
    volatile bool     _stopping;
    volatile bool     _dataHooked;

    /* Synchronization & worker thread calls */
    IOLock           *_lock;
    IOLock           *_rxLock;
    IOLock           *_awdlDiagLock;
    thread_call_t     _pollCall;
    thread_call_t     _rxDrainCall;
    thread_call_t     _awdlDiagCall;

    /* Scan / join state machine */
    Phase                    _phase;
    bool                     _scanPending;
    bool                     _scanServe;
    bool                     _scanLinked;
    uint32_t                 _scanTicks;
    uint32_t                 _scanCh[kScanReqMax];
    uint32_t                 _scanChCount;
    struct rtl_radio_bss    *_scanBss;
    struct rtl_ventura_scan_result *_scanResults;
    uint32_t                 _scanCount;
    uint32_t                 _scanCursor;

    struct rtl_radio_join    _joinReq;
    uint32_t                 _joinTicks;
    uint32_t                 _joinRetries;
    uint32_t                 _joinTrace;
    struct rtl_radio_status  _linkSt;
    bool                     _lastLinkDown;
    bool                     _lastVoluntaryLeave;
    uint32_t                 _lastReason;
    uint32_t                 _authLower;
    uint32_t                 _authUpper;
    uint8_t                  _rsnIe[APPLE80211_MAX_RSN_IE_LEN];
    uint32_t                 _rsnIeLen;
    char                     _countryCode[3];

    /* RX / TX accounting & mbuf queue */
    mbuf_t            _rxHead;
    mbuf_t            _rxTail;
    uint32_t          _rxCount;
    volatile SInt64   _txPkts;
    volatile SInt64   _rxPkts;

    /* Experimental AWDL Ch6 monitor / diagnostic hook (rtlawdl=1) */
    bool              _awdlArmed;
    bool              _awdlHookAttached;
    bool              _awdlTx80211Checked;
    bool              _awdlPortChecked;
    bool              _awdlOffchChecked;
    uint64_t          _awdlRxFrames;
    uint64_t          _awdlRxBytes;
    uint8_t           _awdlLastChan;
    int8_t            _awdlLastRssi;
    uint32_t          _awdlLastLen;
    uint8_t           _awdlLastSubtype;
    uint8_t           _awdlLastSrc[6];
    uint64_t          _awdlLastPublishMs;

    /* Radio ABI helpers */
    IOReturn radio(const char *fn, void *p1 = nullptr, void *p2 = nullptr, void *p3 = nullptr);
    IOReturn radioStatus(struct rtl_radio_status *st);
    IOReturn linkStatus(struct rtl_radio_status *st);
    IOReturn radioTx80211(const uint8_t *frame, uint32_t *len);
    IOReturn radioAwdlPort(const uint8_t *mac);
    IOReturn radioAwdlOffch(uint32_t channel);
    void     syncMac();
    bool     publishMedia();
    void     publishFingerprint();

    /* State machine & datapath */
    void     schedulePoll(uint32_t ms);
    static void pollEntry(thread_call_param_t p0, thread_call_param_t p1);
    void     poll();
    IOReturn startScan(const uint32_t *channels, uint32_t count, bool passive);
    void     finishScan();
    IOReturn startJoin(const struct rtl_radio_join *j);
    void     retryJoin();
    void     reportJoin(bool ok, const struct rtl_radio_status *st);
    void     leave(bool notify, bool voluntary = true, uint32_t reason = 3, const char *why = "unknown");
    void     linkLost();
    void     setDataPath(bool on);
    void     postInterfaceMessage(uint32_t msg, void *data = nullptr, size_t len = 0);
    void     updateMediumLink(bool up, uint32_t rateMbps = 0);

    static void rxHook(void *ctx, void *mbuf);
    static void rxDrainEntry(thread_call_param_t p0, thread_call_param_t p1);
    void     rxDrain();
    void     flushRx();

    /* AWDL Ch6 diagnostic monitor */
    void     setupAwdlDiag();
    void     teardownAwdlDiag();
    static void awdlRxHook(void *ctx, const uint8_t *frame, uint32_t len,
                           int8_t rssi_dbm, uint8_t channel);
    static void awdlDiagEntry(thread_call_param_t p0, thread_call_param_t p1);
    void     publishAwdlDiag();

    /* Classic apple80211Request GET/SET handlers */
    SInt32 handleGet(int req, IO80211Interface *iface, void *data);
    SInt32 handleSet(int req, IO80211Interface *iface, void *data);

    SInt32 getPOWER(struct apple80211_power_data *pd);
    SInt32 setPOWER(struct apple80211_power_data *pd);
    SInt32 getSSID(struct apple80211_ssid_data *sd);
    SInt32 setSSID(struct apple80211_ssid_data *sd);
    SInt32 getBSSID(struct apple80211_bssid_data *bd);
    SInt32 setBSSID(struct apple80211_bssid_data *bd);
    SInt32 getCHANNEL(struct apple80211_channel_data *cd);
    SInt32 setCHANNEL(struct apple80211_channel_data *cd);
    SInt32 getSTATE(struct apple80211_state_data *sd);
    SInt32 getOP_MODE(struct apple80211_opmode_data *od);
    SInt32 getAUTH_TYPE(struct apple80211_authtype_data *ad);
    SInt32 setAUTH_TYPE(struct apple80211_authtype_data *ad);
    SInt32 getPHY_MODE(struct apple80211_phymode_data *pm);
    SInt32 getSUPPORTED_CHANNELS(struct apple80211_sup_channel_data *cd);
    SInt32 getCARD_CAPABILITIES(struct apple80211_capability_data *cd);
    SInt32 getCOUNTRY_CODE(struct apple80211_country_code_data *cd);
    SInt32 setCOUNTRY_CODE(struct apple80211_country_code_data *cd);
    SInt32 getRSSI(struct apple80211_rssi_data *rd);
    SInt32 getNOISE(struct apple80211_noise_data *nd);
    SInt32 getRATE(struct apple80211_rate_data *rd);
    SInt32 getRATE_SET(struct apple80211_rate_set_data *rs);
    SInt32 getMCS(struct apple80211_mcs_data *md);
    SInt32 getHT_CAPABILITY(struct apple80211_ht_capability *hc);
    SInt32 getTXPOWER(struct apple80211_txpower_data *tp);
    SInt32 setTXPOWER(struct apple80211_txpower_data *tp);
    SInt32 getDRIVER_VERSION(struct apple80211_version_data *vd);
    SInt32 getHARDWARE_VERSION(struct apple80211_version_data *vd);
    SInt32 setSCAN_REQ(struct apple80211_scan_data *sd);
    SInt32 setSCAN_REQ_MULTIPLE(void *data);
    SInt32 getSCAN_RESULT(struct apple80211_scan_result **sr);
    SInt32 setASSOCIATE(struct apple80211_assoc_data *ad);
    SInt32 setDISASSOCIATE(void *data);
    SInt32 setCIPHER_KEY(struct apple80211_key *key);
    SInt32 getLINK_CHANGED_EVENT_DATA(struct apple80211_link_changed_event_data *ed);

    /* Helpers */
    bool   extractCountryCode(char cc[2]) const;
    void   logMsg(const char *fmt, ...) __printflike(2, 3);
};

#endif /* _RTL8188_VENTURA_CONTROLLER_HPP */
