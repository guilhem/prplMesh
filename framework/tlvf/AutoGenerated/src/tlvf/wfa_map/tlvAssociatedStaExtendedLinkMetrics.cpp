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

#include <tlvf/wfa_map/tlvAssociatedStaExtendedLinkMetrics.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvAssociatedStaExtendedLinkMetrics::tlvAssociatedStaExtendedLinkMetrics(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvAssociatedStaExtendedLinkMetrics::tlvAssociatedStaExtendedLinkMetrics(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvAssociatedStaExtendedLinkMetrics::~tlvAssociatedStaExtendedLinkMetrics() {
}
const eTlvTypeMap& tlvAssociatedStaExtendedLinkMetrics::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvAssociatedStaExtendedLinkMetrics::length() {
    return (const uint16_t&)(*m_length);
}

sMacAddr& tlvAssociatedStaExtendedLinkMetrics::associated_sta() {
    return (sMacAddr&)(*m_associated_sta);
}

uint8_t& tlvAssociatedStaExtendedLinkMetrics::metrics_list_length() {
    return (uint8_t&)(*m_metrics_list_length);
}

std::tuple<bool, tlvAssociatedStaExtendedLinkMetrics::sMetrics&> tlvAssociatedStaExtendedLinkMetrics::metrics_list(size_t idx) {
    bool ret_success = ( (m_metrics_list_idx__ > 0) && (m_metrics_list_idx__ > idx) );
    size_t ret_idx = ret_success ? idx : 0;
    if (!ret_success) {
        TLVF_LOG(ERROR) << "Requested index is greater than the number of available entries";
    }
    return std::forward_as_tuple(ret_success, m_metrics_list[ret_idx]);
}

bool tlvAssociatedStaExtendedLinkMetrics::alloc_metrics_list(size_t count) {
    if (m_lock_order_counter__ > 0) {;
        TLVF_LOG(ERROR) << "Out of order allocation for variable length list metrics_list, abort!";
        return false;
    }
    size_t len = sizeof(sMetrics) * count;
    if(getBuffRemainingBytes() < len )  {
        TLVF_LOG(ERROR) << "Not enough available space on buffer - can't allocate";
        return false;
    }
    m_lock_order_counter__ = 0;
    uint8_t *src = (uint8_t *)&m_metrics_list[*m_metrics_list_length];
    uint8_t *dst = src + len;
    if (!m_parse__) {
        size_t move_length = getBuffRemainingBytes(src) - len;
        std::copy_n(src, move_length, dst);
    }
    m_metrics_list_idx__ += count;
    *m_metrics_list_length += count;
    if (!buffPtrIncrementSafe(len)) {
        return false;
    }
    if(m_length){ (*m_length) += len; }
    if (!m_parse__) { 
        for (size_t i = m_metrics_list_idx__ - count; i < m_metrics_list_idx__; i++) { m_metrics_list[i].struct_init(); }
    }
    return true;
}

void tlvAssociatedStaExtendedLinkMetrics::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_associated_sta->struct_swap();
    for (size_t i = 0; i < m_metrics_list_idx__; i++){
        m_metrics_list[i].struct_swap();
    }
}

bool tlvAssociatedStaExtendedLinkMetrics::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvAssociatedStaExtendedLinkMetrics::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sMacAddr); // associated_sta
    class_size += sizeof(uint8_t); // metrics_list_length
    return class_size;
}

bool tlvAssociatedStaExtendedLinkMetrics::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_ASSOCIATED_STA_EXTENDED_LINK_METRICS;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_associated_sta = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_associated_sta->struct_init(); }
    m_metrics_list_length = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!m_parse__) *m_metrics_list_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_metrics_list = reinterpret_cast<sMetrics*>(m_buff_ptr__);
    uint8_t metrics_list_length = *m_metrics_list_length;
    m_metrics_list_idx__ = metrics_list_length;
    if (!buffPtrIncrementSafe(sizeof(sMetrics) * (metrics_list_length))) {
        return false;
    }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_ASSOCIATED_STA_EXTENDED_LINK_METRICS) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_ASSOCIATED_STA_EXTENDED_LINK_METRICS) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


