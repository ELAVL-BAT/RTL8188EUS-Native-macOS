// SPDX-License-Identifier: GPL-2.0-only
bool RTWUSBController::usesLegacyHighThroughput() const {
    const auto&ic=core_.sc_ic;const auto&r=core_.rate_config;
    return family_==RTW_WIFI_RTL8188EU&&
        running_&&!stopping_&&ic.ic_state==IEEE80211_S_RUN&&ic.ic_bss&&
        (ic.ic_bss->ni_flags&IEEE80211_NODE_HT)&&r.ht&&r.raid<=1&&
        (r.rate_mask&0x0ffff000U)&&!r.bw40&&!r.sgi40&&
        !(r.rate_mask&0x0ff00000U);
}
bool RTWUSBController::acceptsLegacyReceiveRate(const rtw_rx_packet&p) const {
    if(p.rate_index<12)return true;
    return usesLegacyHighThroughput()&&p.rate_index<12U+8U*core_.nrxchains&&
        !p.bandwidth_code;
}
uint8_t RTWUSBController::legacyHostHTRate() const {
    const auto&r=rateControl_;
    if(r.hostHTCount&&r.hostHTIndex<r.hostHTCount&&
       (core_.rate_config.rate_mask&(1U<<r.hostHTRates[r.hostHTIndex])))
        return r.hostHTRates[r.hostHTIndex];
    /* A stale feedback epoch disables adaptation, retaining a conservative
     * negotiated explicit rate until the next complete transport reset. */
    for(uint8_t hw=12;hw<20;++hw)if(core_.rate_config.rate_mask&(1U<<hw))return hw;
    return 0;
}
bool RTWUSBController::usesLegacyFirmwareRate() const {
    /* 8188EU uses CCX/AMRR host rate control, not firmware RA. */
    return false;
}
rtw_packet_error RTWUSBController::decodeUSBFrame(rtw_rx_iterator*it,
    rtw_8192eu_rx_frame*out,uint8_t*reportType) const {
    if(out)memset(out,0,sizeof(*out));
    if(reportType)*reportType=0;
    if(!out||!reportType)return RTW_PACKETS_BAD_ARGUMENT;
    if(is88Family())return decode88USBFrame(it,out,reportType);
    if(family_!=RTW_WIFI_RTL8188EU)return RTW_PACKETS_BAD_ARGUMENT;
    rtw_92c_rx_frame old{};
    auto result=rtw_92c_rx_next(it,1,&old);
    if(result!=RTW_PACKETS_OK)return result;
    /* RTL8188EU RXDW3[5:0] (rxmcs) already encodes HT MCS0..7 in the unified
     * HW-rate range (12..19, DESC_RATE_MCS0 = 0x0c) when RXDW3[6] (rxht) is set.
     * Only offset 0-based HT indices (< 12) so 12..19 are not shifted to 24..31
     * and rejected by acceptsLegacyReceiveRate() on 1T1R hardware. */
    out->payload=old.packet;
    if(old.ht&&!old.report_type&&old.packet.rate_index<12U)
        out->payload.rate_index=(uint8_t)(12U+old.packet.rate_index);
    out->report_is_c2h=old.report_type!=0;
    out->security_code=old.security_code;out->sw_decrypt_required=old.sw_decrypt_required;
    *reportType=old.report_type;return RTW_PACKETS_OK;
}
