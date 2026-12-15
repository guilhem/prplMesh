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

#include <tlvf/wfa_map/tlvProfile2Default802dotQSettings.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvProfile2Default802dotQSettings::tlvProfile2Default802dotQSettings(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvProfile2Default802dotQSettings::tlvProfile2Default802dotQSettings(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvProfile2Default802dotQSettings::~tlvProfile2Default802dotQSettings() {
}
const eTlvTypeMap& tlvProfile2Default802dotQSettings::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvProfile2Default802dotQSettings::length() {
    return (const uint16_t&)(*m_length);
}

uint16_t& tlvProfile2Default802dotQSettings::primary_vlan_id() {
    return (uint16_t&)(*m_primary_vlan_id);
}

uint8_t& tlvProfile2Default802dotQSettings::default_pcp() {
    return (uint8_t&)(*m_default_pcp);
}

void tlvProfile2Default802dotQSettings::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_primary_vlan_id));
}

bool tlvProfile2Default802dotQSettings::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvProfile2Default802dotQSettings::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(uint16_t); // primary_vlan_id
    class_size += sizeof(uint8_t); // default_pcp
    return class_size;
}

bool tlvProfile2Default802dotQSettings::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_PROFILE2_DEFAULT_802_1Q_SETTINGS;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_primary_vlan_id = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint16_t); }
    m_default_pcp = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_PROFILE2_DEFAULT_802_1Q_SETTINGS) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_PROFILE2_DEFAULT_802_1Q_SETTINGS) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


