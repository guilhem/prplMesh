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

#include <tlvf/wfa_map/tlvUnassociatedStaLinkMetricsResponse.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvUnassociatedStaLinkMetricsResponse::tlvUnassociatedStaLinkMetricsResponse(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvUnassociatedStaLinkMetricsResponse::tlvUnassociatedStaLinkMetricsResponse(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvUnassociatedStaLinkMetricsResponse::~tlvUnassociatedStaLinkMetricsResponse() {
}
const eTlvTypeMap& tlvUnassociatedStaLinkMetricsResponse::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvUnassociatedStaLinkMetricsResponse::length() {
    return (const uint16_t&)(*m_length);
}

uint8_t& tlvUnassociatedStaLinkMetricsResponse::operating_class_of_channel_list() {
    return (uint8_t&)(*m_operating_class_of_channel_list);
}

uint8_t& tlvUnassociatedStaLinkMetricsResponse::sta_list_length() {
    return (uint8_t&)(*m_sta_list_length);
}

std::tuple<bool, tlvUnassociatedStaLinkMetricsResponse::sStaMetrics&> tlvUnassociatedStaLinkMetricsResponse::sta_list(size_t idx) {
    bool ret_success = ( (m_sta_list_idx__ > 0) && (m_sta_list_idx__ > idx) );
    size_t ret_idx = ret_success ? idx : 0;
    if (!ret_success) {
        TLVF_LOG(ERROR) << "Requested index is greater than the number of available entries";
    }
    return std::forward_as_tuple(ret_success, m_sta_list[ret_idx]);
}

bool tlvUnassociatedStaLinkMetricsResponse::alloc_sta_list(size_t count) {
    if (m_lock_order_counter__ > 0) {;
        TLVF_LOG(ERROR) << "Out of order allocation for variable length list sta_list, abort!";
        return false;
    }
    size_t len = sizeof(sStaMetrics) * count;
    if(getBuffRemainingBytes() < len )  {
        TLVF_LOG(ERROR) << "Not enough available space on buffer - can't allocate";
        return false;
    }
    m_lock_order_counter__ = 0;
    uint8_t *src = (uint8_t *)&m_sta_list[*m_sta_list_length];
    uint8_t *dst = src + len;
    if (!m_parse__) {
        size_t move_length = getBuffRemainingBytes(src) - len;
        std::copy_n(src, move_length, dst);
    }
    m_sta_list_idx__ += count;
    *m_sta_list_length += count;
    if (!buffPtrIncrementSafe(len)) {
        return false;
    }
    if(m_length){ (*m_length) += len; }
    if (!m_parse__) { 
        for (size_t i = m_sta_list_idx__ - count; i < m_sta_list_idx__; i++) { m_sta_list[i].struct_init(); }
    }
    return true;
}

void tlvUnassociatedStaLinkMetricsResponse::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    for (size_t i = 0; i < m_sta_list_idx__; i++){
        m_sta_list[i].struct_swap();
    }
}

bool tlvUnassociatedStaLinkMetricsResponse::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvUnassociatedStaLinkMetricsResponse::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(uint8_t); // operating_class_of_channel_list
    class_size += sizeof(uint8_t); // sta_list_length
    return class_size;
}

bool tlvUnassociatedStaLinkMetricsResponse::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_UNASSOCIATED_STA_LINK_METRICS_RESPONSE;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_operating_class_of_channel_list = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_sta_list_length = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!m_parse__) *m_sta_list_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_sta_list = reinterpret_cast<sStaMetrics*>(m_buff_ptr__);
    uint8_t sta_list_length = *m_sta_list_length;
    m_sta_list_idx__ = sta_list_length;
    if (!buffPtrIncrementSafe(sizeof(sStaMetrics) * (sta_list_length))) {
        return false;
    }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_UNASSOCIATED_STA_LINK_METRICS_RESPONSE) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_UNASSOCIATED_STA_LINK_METRICS_RESPONSE) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


