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

#include <tlvf/wfa_map/tlvTunnelledSourceInfo.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvTunnelledSourceInfo::tlvTunnelledSourceInfo(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvTunnelledSourceInfo::tlvTunnelledSourceInfo(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvTunnelledSourceInfo::~tlvTunnelledSourceInfo() {
}
const eTlvTypeMap& tlvTunnelledSourceInfo::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvTunnelledSourceInfo::length() {
    return (const uint16_t&)(*m_length);
}

sMacAddr& tlvTunnelledSourceInfo::mac() {
    return (sMacAddr&)(*m_mac);
}

void tlvTunnelledSourceInfo::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_mac->struct_swap();
}

bool tlvTunnelledSourceInfo::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvTunnelledSourceInfo::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sMacAddr); // mac
    return class_size;
}

bool tlvTunnelledSourceInfo::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_TUNNELLED_SOURCE_INFO;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_mac = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_mac->struct_init(); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_TUNNELLED_SOURCE_INFO) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_TUNNELLED_SOURCE_INFO) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


