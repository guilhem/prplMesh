///////////////////////////////////////
// AUTO GENERATED FILE - DO NOT EDIT //
///////////////////////////////////////

/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <tlvf/wfa_map/tlvChannelScanReportingPolicy.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvChannelScanReportingPolicy::tlvChannelScanReportingPolicy(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvChannelScanReportingPolicy::tlvChannelScanReportingPolicy(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvChannelScanReportingPolicy::~tlvChannelScanReportingPolicy() {
}
const eTlvTypeMap& tlvChannelScanReportingPolicy::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvChannelScanReportingPolicy::length() {
    return (const uint16_t&)(*m_length);
}

tlvChannelScanReportingPolicy::eReportIndependentChannelScan& tlvChannelScanReportingPolicy::report_independent_channel_scans() {
    return (eReportIndependentChannelScan&)(*m_report_independent_channel_scans);
}

void tlvChannelScanReportingPolicy::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(8*sizeof(eReportIndependentChannelScan), reinterpret_cast<uint8_t*>(m_report_independent_channel_scans));
}

bool tlvChannelScanReportingPolicy::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvChannelScanReportingPolicy::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(eReportIndependentChannelScan); // report_independent_channel_scans
    return class_size;
}

bool tlvChannelScanReportingPolicy::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_CHANNEL_SCAN_REPORTING_POLICY;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_report_independent_channel_scans = reinterpret_cast<eReportIndependentChannelScan*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(eReportIndependentChannelScan))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(eReportIndependentChannelScan); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_CHANNEL_SCAN_REPORTING_POLICY) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_CHANNEL_SCAN_REPORTING_POLICY) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


