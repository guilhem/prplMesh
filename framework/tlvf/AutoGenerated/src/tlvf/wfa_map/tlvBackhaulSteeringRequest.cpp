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

#include <tlvf/wfa_map/tlvBackhaulSteeringRequest.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvBackhaulSteeringRequest::tlvBackhaulSteeringRequest(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvBackhaulSteeringRequest::tlvBackhaulSteeringRequest(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvBackhaulSteeringRequest::~tlvBackhaulSteeringRequest() {
}
const eTlvTypeMap& tlvBackhaulSteeringRequest::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvBackhaulSteeringRequest::length() {
    return (const uint16_t&)(*m_length);
}

sMacAddr& tlvBackhaulSteeringRequest::backhaul_station_mac() {
    return (sMacAddr&)(*m_backhaul_station_mac);
}

sMacAddr& tlvBackhaulSteeringRequest::target_bssid() {
    return (sMacAddr&)(*m_target_bssid);
}

uint8_t& tlvBackhaulSteeringRequest::operating_class() {
    return (uint8_t&)(*m_operating_class);
}

uint8_t& tlvBackhaulSteeringRequest::target_channel_number() {
    return (uint8_t&)(*m_target_channel_number);
}

void tlvBackhaulSteeringRequest::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_backhaul_station_mac->struct_swap();
    m_target_bssid->struct_swap();
}

bool tlvBackhaulSteeringRequest::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvBackhaulSteeringRequest::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sMacAddr); // backhaul_station_mac
    class_size += sizeof(sMacAddr); // target_bssid
    class_size += sizeof(uint8_t); // operating_class
    class_size += sizeof(uint8_t); // target_channel_number
    return class_size;
}

bool tlvBackhaulSteeringRequest::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_BACKHAUL_STEERING_REQUEST;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_backhaul_station_mac = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_backhaul_station_mac->struct_init(); }
    m_target_bssid = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_target_bssid->struct_init(); }
    m_operating_class = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_target_channel_number = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_BACKHAUL_STEERING_REQUEST) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_BACKHAUL_STEERING_REQUEST) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


