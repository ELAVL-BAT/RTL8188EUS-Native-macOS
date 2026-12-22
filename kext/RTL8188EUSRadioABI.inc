// SPDX-License-Identifier: GPL-2.0-only
/* RTL8188EU / RTL8188EUS RTLRadioABI (ABI-2) backend helpers.
 * Included inside kext/RTWUSBController.cpp; all methods run under the
 * controller's serialized IOWorkLoop / IOCommandGate. */

void RTWUSBController::pushCcxSource(bool isAwdl) {
    if (ccxSourceCount_ >= kCcxSourceRing) {
        ccxSourceHead_ = (ccxSourceHead_ + 1U) % kCcxSourceRing;
        --ccxSourceCount_;
    }
    ccxSourceRing_[ccxSourceTail_] = isAwdl ? 1U : 0U;
    ccxSourceTail_ = (ccxSourceTail_ + 1U) % kCcxSourceRing;
    ++ccxSourceCount_;
}

bool RTWUSBController::popCcxSource(bool *isAwdl) {
    if (!ccxSourceCount_) return false;
    const uint8_t value = ccxSourceRing_[ccxSourceHead_];
    ccxSourceHead_ = (ccxSourceHead_ + 1U) % kCcxSourceRing;
    --ccxSourceCount_;
    if (isAwdl) *isAwdl = (value != 0U);
    return true;
}

void RTWUSBController::clearCcxSources() {
    radioAwdlTxPending_ = 0;
    ccxSourceHead_ = ccxSourceTail_ = ccxSourceCount_ = 0;
    bzero(ccxSourceRing_, sizeof(ccxSourceRing_));
}

bool RTWUSBController::permitsRadioChannel(uint8_t ch) const {
    if (is88Family()) return permits88Channel(ch);
    if (family_ == RTW_WIFI_RTL8188EU) return ch >= 1U && ch <= 13U;
    return false;
}

uint8_t RTWUSBController::radio88EActiveChannel() const {
    if (radioOffchState_ && radioOffchChannel_ >= 1U && radioOffchChannel_ <= 13U)
        return radioOffchChannel_;
    const auto &ic = core_.sc_ic;
    if (ic.ic_state == IEEE80211_S_RUN && ic.ic_bss &&
        ic.ic_bss->ni_chan && ic.ic_bss->ni_chan != IEEE80211_CHAN_ANYC) {
        const unsigned ch = ieee80211_chan2ieee(const_cast<ieee80211com *>(&ic), ic.ic_bss->ni_chan);
        if (ch >= 1U && ch <= 13U) return (uint8_t)ch;
    }
    if (radio88EActiveChannel_ >= 1U && radio88EActiveChannel_ <= 13U)
        return radio88EActiveChannel_;
    if (radioIdleChannel_ >= 1U && radioIdleChannel_ <= 13U)
        return (uint8_t)radioIdleChannel_;
    return 1U;
}

int RTWUSBController::awdl88ERcr() {
    if (ioError(this)) return ioError(this);
    const uint32_t rcr = readRegister(R92C_RCR, 4);
    if (ioError(this)) return ioError(this);
    uint32_t want = rcr;
    if (radioAwdlPort_) {
        want &= ~R92C_RCR_CBSSID_DATA;
        want |= R92C_RCR_AAP | R92C_RCR_APM | R92C_RCR_AM |
                R92C_RCR_AB | R92C_RCR_ADF | R92C_RCR_AMF;
    } else {
        if (core_.sc_ic.ic_opmode == IEEE80211_M_STA)
            want &= ~R92C_RCR_AAP;
        if (core_.sc_ic.ic_state == IEEE80211_S_RUN)
            want |= R92C_RCR_CBSSID_DATA;
    }
    if (want != rcr) {
        const int e = writeRegister(R92C_RCR, 4, want);
        if (e) return e;
    }
    if (radioAwdlPort_) {
        int e = writeRegister(R92C_RXFLTMAP0, 2, 0xffffU);
        if (!e) e = writeRegister(R92C_RXFLTMAP2, 2, 0xffffU);
        if (e) return e;
    }
    return ioError(this);
}

int RTWUSBController::apply88EAwdlPort(bool on) {
    static const uint8_t awdlBSSID[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    int e = 0;
    if (on) {
        for (unsigned i = 0; i < 6 && !e; ++i)
            e = writeRegister((uint16_t)(0x0700U + i), 1, radioAwdlPortMac_[i]);
        for (unsigned i = 0; i < 6 && !e; ++i)
            e = writeRegister((uint16_t)(0x0708U + i), 1, awdlBSSID[i]);
        if (e) return e;
    }
    const uint32_t msr = readRegister(R92C_MSR, 1);
    if ((e = ioError(this)) != 0) return e;
    const uint8_t nextMsr = (uint8_t)((msr & ~0x0cU) | (on ? (R92C_MSR_NETTYPE_ADHOC << 2) : 0U));
    if ((e = writeRegister(R92C_MSR, 1, nextMsr)) != 0) return e;
    if (!on) {
        for (uint16_t reg = 0x0700U; reg <= 0x070dU && !e; ++reg)
            e = writeRegister(reg, 1, 0U);
        if (e) return e;
    }
    return awdl88ERcr();
}

IOReturn RTWUSBController::radio88ETx80211(const uint8_t *frame, uint32_t *len) {
    if (!frame || !len) return kIOReturnBadArgument;
    const uint32_t length = *len;
    if (length < sizeof(ieee80211_frame) || length > 4096U)
        return kIOReturnBadArgument;
    static const uint8_t awdlBSSID[6] = {0x00, 0x25, 0x00, 0xff, 0x94, 0x73};
    const uint8_t type = frame[0] & IEEE80211_FC0_TYPE_MASK;
    const uint8_t direction = frame[1] & IEEE80211_FC1_DIR_MASK;
    const bool data = type == IEEE80211_FC0_TYPE_DATA;
    const bool qos = data && (frame[0] & IEEE80211_FC0_SUBTYPE_QOS) != 0;
    if (type == IEEE80211_FC0_TYPE_CTL) return kIOReturnBadArgument;
    if (data && (direction != IEEE80211_FC1_DIR_NODS ||
                 memcmp(frame + 16, awdlBSSID, 6)))
        return kIOReturnBadArgument;
    if (qos && length < sizeof(ieee80211_frame) + 2U)
        return kIOReturnBadArgument;
    if (!attached_ || core_.core_error || !running_ || stopping_ || !present_ ||
        sleeping_ || usbError_ != kIOReturnSuccess)
        return kIOReturnNotReady;
    if (core_.sc_ic.ic_state == IEEE80211_S_SCAN &&
        (!browseScanComplete_ || joinRequested_) && !radioOffchState_)
        return kIOReturnBusy;

    unsigned index = RTW_TRANSFER_SLOTS;
    IOInterruptState lock = IOSimpleLockLockDisableInterrupt(completionLock_);
    for (unsigned i = RXSlots; i < RTW_TRANSFER_SLOTS; ++i)
        if (!(ledger_.pending & (1U << i))) { index = i; break; }
    IOSimpleLockUnlockEnableInterrupt(completionLock_, lock);
    if (index == RTW_TRANSFER_SLOTS) return kIOReturnNoResources;

    const bool multicast = (frame[4] & 1U) != 0;
    const uint8_t tid = qos ? (uint8_t)(frame[24] & 7U) : 0U;
    const unsigned ac = data ? (qos ? ieee80211_up_to_ac(&core_.sc_ic, tid) : EDCA_AC_BE) : EDCA_AC_VO;
    const uint16_t sequence = (uint16_t)((++radioNextSeq_ << 4) & 0xfff0U);

    rtw_92e_tx_options opts{};
    int qosArg = 0;
    int requestCCX = 0;
    unsigned pipe = core_.ac2idx[EDCA_AC_VO];
    if (!data) {
        opts.data = 0;
        opts.multicast = multicast ? 1 : 0;
        opts.raid = 5;          /* OFDM 11g */
        opts.rate = 4;          /* OFDM 6 Mbps */
        opts.qsel = R92C_TXDW1_QSEL_MGNT;
        qosArg = 0;
        requestCCX = 0;
        pipe = core_.ac2idx[EDCA_AC_VO];
    } else if (multicast) {
        const uint8_t rate = (uint8_t)(radioAwdlRate_ && radioAwdlRate_ < 12U ? radioAwdlRate_ : 6U);
        opts.data = 0;          /* encoder forbids data=1 && multicast=1 */
        opts.multicast = 1;
        opts.raid = 5;
        opts.rate = rate;
        opts.qsel = R92C_TXDW1_QSEL_MGNT;
        qosArg = qos ? 1 : 0;
        requestCCX = 0;
        pipe = core_.ac2idx[EDCA_AC_VO];
    } else {
        uint8_t rate = (uint8_t)(radioAwdlRate_ ? radioAwdlRate_ : 6U);
        if (rate >= 12U && !qos) rate = 6U;
        static const uint8_t queues[4] = {0, 2, 5, 7};
        opts.data = 1;
        opts.multicast = 0;
        opts.raid = (rate >= 12U) ? 1 : 5;
        opts.rate = rate;
        opts.qsel = qos ? tid : queues[ac];
        qosArg = qos ? 1 : 0;
        requestCCX = 1;
        pipe = core_.ac2idx[ac];
    }
    opts.sequence = (uint16_t)(sequence >> 4);
    opts.firmware_rate = 0;
    opts.short_preamble = 0;

    if (pipe >= endpoints_.num_bulk_out || !txPipes_[pipe])
        return kIOReturnBadArgument;

    uint8_t descriptor[RTW_92C_TX_DESCRIPTOR_BYTES]{};
    if (!rtw_92c_make_tx_descriptor_ex(length, 1, qosArg, &opts, descriptor) ||
        !rtw_92c_tx_report_request(1, requestCCX, descriptor))
        return kIOReturnBadArgument;

    size_t total = 0;
    if (rtw_tx_total_transfer_size_for_descriptor(RTW_92C_TX_DESCRIPTOR_BYTES, length,
                                                  txMPS_[pipe], &total) != RTW_PACKETS_OK ||
        total > TXCapacity)
        return kIOReturnBadArgument;

    auto *t = &transfers_[index];
    auto *bytes = static_cast<uint8_t *>(t->memory->getBytesNoCopy());
    bzero(bytes, total);
    memcpy(bytes, descriptor, RTW_92C_TX_DESCRIPTOR_BYTES);
    memcpy(bytes + RTW_92C_TX_DESCRIPTOR_BYTES, frame, length);
    bytes[RTW_92C_TX_DESCRIPTOR_BYTES + 22] = (uint8_t)(sequence & 0xffU);
    bytes[RTW_92C_TX_DESCRIPTOR_BYTES + 23] = (uint8_t)(sequence >> 8U);

    const int error = submit(index, txPipes_[pipe], (uint32_t)total);
    if (error) return error == ENOBUFS ? kIOReturnNoResources : fromErrno(error);
    if (requestCCX) {
        ++radioAwdlTxPending_;
        pushCcxSource(true);
    }
    return kIOReturnSuccess;
}

IOReturn RTWUSBController::radio88ESetChannel(const uint32_t *channel) {
    if (!channel) return kIOReturnBadArgument;
    const uint32_t ch = *channel;
    if (ch < 1U || ch > 13U) return kIOReturnBadArgument;
    if (!attached_ || !present_ || sleeping_ || usbError_ != kIOReturnSuccess ||
        core_.core_error)
        return kIOReturnNotReady;
    auto &ic = core_.sc_ic;
    if (ic.ic_state == IEEE80211_S_AUTH || ic.ic_state == IEEE80211_S_ASSOC ||
        ic.ic_state == IEEE80211_S_RUN ||
        (ic.ic_state == IEEE80211_S_SCAN && (!browseScanComplete_ || joinRequested_)))
        return kIOReturnBusy;

    userRadioDisabled_ = false;
    const int recovery = recoverFamilyForControl();
    if (recovery) return fromErrno(recovery);

    if (!running_) {
        const IOReturn en = enableStation();
        if (en != kIOReturnSuccess) return en;
        cancelScan(this);
        ic.ic_flags &= ~IEEE80211_F_ASCAN;
        browseScanComplete_ = true;
        scanDiag_.state = rtw::ScanDiagnosticState::Complete;
        scanDiag_.lastError = 0;
        publishScanDiagnostics();
    }

    (void)writeRegister(R92C_RXFLTMAP0, 2, 0xffffU);
    (void)writeRegister(R92C_RXFLTMAP2, 2, 0xffffU);
    rtwn_set_chan(&core_, &ic.ic_channels[ch], nullptr);
    if (rtwn_io_error(&core_)) return kIOReturnIOError;
    radioIdleChannel_ = ch;
    radio88EActiveChannel_ = (uint8_t)ch;
    if (radioAwdlPort_) {
        const int portErr = apply88EAwdlPort(true);
        if (portErr) return fromErrno(portErr);
    }
    return kIOReturnSuccess;
}

void RTWUSBController::radio88EAwdlNullFrame(uint8_t powerManagement) {
    auto &ic = core_.sc_ic;
    auto *n = ic.ic_bss;
    if (!n || ic.ic_state != IEEE80211_S_RUN || !running_ || stopping_) return;
    uint32_t chunks = 0;
    mbuf_t packet = nullptr;
    if (mbuf_allocpacket(MBUF_DONTWAIT, 24, &chunks, &packet) || !packet) return;
    uint8_t frame[24]{};
    frame[0] = IEEE80211_FC0_VERSION_0 | IEEE80211_FC0_TYPE_DATA | IEEE80211_FC0_SUBTYPE_NODATA;
    frame[1] = (uint8_t)(IEEE80211_FC1_DIR_TODS |
                         (powerManagement ? IEEE80211_FC1_PWR_MGT : 0U));
    memcpy(frame + 4, n->ni_bssid, 6);
    memcpy(frame + 10, ic.ic_myaddr, 6);
    memcpy(frame + 16, n->ni_bssid, 6);
    const uint16_t sequence = (uint16_t)((++radioNextSeq_ << 4) & 0xfff0U);
    frame[22] = (uint8_t)(sequence & 0xffU);
    frame[23] = (uint8_t)(sequence >> 8U);
    if (mbuf_copyback(packet, 0, sizeof(frame), frame, MBUF_DONTWAIT)) {
        mbuf_freem(packet);
        return;
    }
    ieee80211_ref_node(n);
    if (sendFrame(packet, n)) ieee80211_release_node(&ic, n);
}

IOReturn RTWUSBController::radio88EAwdlOffch(const uint32_t *channel) {
    if (!channel) return kIOReturnBadArgument;
    const uint32_t ch = *channel;
    radioOffchLastErr_ = 0;
    radioOffchLastStep_ = 0;
    if (ch != 0U && (ch < 1U || ch > 13U)) {
        radioOffchLastErr_ = EINVAL;
        radioOffchLastStep_ = 5;
        return kIOReturnBadArgument;
    }
    if (!attached_ || !present_ || sleeping_ || usbError_ != kIOReturnSuccess ||
        core_.core_error)
        return kIOReturnNoDevice;
    if (!running_ || stopping_)
        return kIOReturnNotReady;
    if (rxRecovery_.pending) return kIOReturnBusy;
    auto &ic = core_.sc_ic;
    if (ch == 0U && (ic.ic_state != IEEE80211_S_RUN || !ic.ic_bss)) {
        radioOffchState_ = 0;
        radioOffchChannel_ = 0;
        return kIOReturnSuccess;
    }
    if (ic.ic_state != IEEE80211_S_RUN || !ic.ic_bss ||
        !ic.ic_bss->ni_chan || ic.ic_bss->ni_chan == IEEE80211_CHAN_ANYC)
        return kIOReturnBusy;

    const unsigned homeUnsigned = ieee80211_chan2ieee(&ic, ic.ic_bss->ni_chan);
    if (homeUnsigned < 1U || homeUnsigned > 13U) return kIOReturnNotReady;
    const uint8_t home = (uint8_t)homeUnsigned;
    auto fastSetChan88E = [&](uint8_t target) {
        /* 20 MHz 2.4 GHz AWDL off-channel hop: rtwn_set_chan() performs ~18
         * synchronous USB control transfers (~44.5 ms), exceeding AWDL's 20 ms
         * early-wake cap and missing every 16.4 ms AW. Update only the RF
         * channel word (~2 ms); 20 MHz BB/MAC and TX power stay intact. */
        rtwn_rf_write(&core_, 0, R92C_RF_CHNLBW,
            (core_.rf_chnlbw[0] & ~0xfffU) | (uint32_t)target | R88E_RF_CHNLBW_BW20);
    };

    if (ch == 0U || ch == home) {
        if (radioOffchState_) {
            ++radioOffchDiag_.back;
            fastSetChan88E(home);
            const int err = rtwn_io_error(&core_);
            radioOffchState_ = 0;
            radioOffchChannel_ = 0;
            radio88EActiveChannel_ = home;
            if (err) {
                radioOffchLastErr_ = err;
                radioOffchLastStep_ = 4;
                ++radioOffchDiag_.latched;
                core_.core_error = err;
                publishOffchDiag(true);
                return fromErrno(err);
            }
            radio88EAwdlNullFrame(0);
            rtwn_start(&ic.ic_if);
            serviceTXOutputQueue();
            publishOffchDiag(false);
        }
        return kIOReturnSuccess;
    }

    if (radioOffchState_ == 0U) {
        radio88EAwdlNullFrame(1);
        radioOffchState_ = 1U;
    }
    ++radioOffchDiag_.out;
    radioOffchChannel_ = (uint8_t)ch;
    fastSetChan88E((uint8_t)ch);
    const int err = rtwn_io_error(&core_);
    if (err) {
        ++radioOffchDiag_.outFail;
        radioOffchLastErr_ = err;
        radioOffchLastStep_ = 2;
        rtwn_set_chan(&core_, &ic.ic_channels[home], nullptr);
        radioOffchState_ = 0;
        radioOffchChannel_ = 0;
        radio88EActiveChannel_ = home;
        publishOffchDiag(true);
        return fromErrno(err);
    }
    radio88EActiveChannel_ = (uint8_t)ch;
    publishOffchDiag(false);
    return kIOReturnSuccess;
}

IOReturn RTWUSBController::radioAwdlWidth(const uint32_t *channel, uint32_t *mhz, uint32_t *upper) {
    if (!channel || !mhz) return kIOReturnBadArgument;
    const uint32_t ch = *channel;
    if (ch == 0U || ch > 255U || !permitsRadioChannel((uint8_t)ch))
        return kIOReturnBadArgument;
    if (family_ == RTW_WIFI_RTL8188EU || ch <= 14U) {
        *mhz = 20U;
        if (upper) *upper = 0U;
        return kIOReturnSuccess;
    }
    if (core_.sc_ic.ic_state == IEEE80211_S_RUN && r88Operating_.primary == ch &&
        r88Operating_.width_mhz) {
        *mhz = r88Operating_.width_mhz;
        if (upper)
            *upper = (r88Operating_.width_mhz == 40U && r88Operating_.primary_index == 1U) ? 1U : 0U;
    } else {
        *mhz = 20U;
        if (upper) *upper = 0U;
    }
    return kIOReturnSuccess;
}
