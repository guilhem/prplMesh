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

#include <tlvf/wfa_map/tlvProfile2ApRadioAdvancedCapabilities.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvProfile2ApRadioAdvancedCapabilities::tlvProfile2ApRadioAdvancedCapabilities(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvProfile2ApRadioAdvancedCapabilities::tlvProfile2ApRadioAdvancedCapabilities(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvProfile2ApRadioAdvancedCapabilities::~tlvProfile2ApRadioAdvancedCapabilities() {
}
const eTlvTypeMap& tlvProfile2ApRadioAdvancedCapabilities::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvProfile2ApRadioAdvancedCapabilities::length() {
    return (const uint16_t&)(*m_length);
}

sMacAddr& tlvProfile2ApRadioAdvancedCapabilities::radio_uid() {
    return (sMacAddr&)(*m_radio_uid);
}

tlvProfile2ApRadioAdvancedCapabilities::sAdvancedRadioCapabilities& tlvProfile2ApRadioAdvancedCapabilities::advanced_radio_capabilities() {
    return (sAdvancedRadioCapabilities&)(*m_advanced_radio_capabilities);
}

void tlvProfile2ApRadioAdvancedCapabilities::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_radio_uid->struct_swap();
    m_advanced_radio_capabilities->struct_swap();
}

bool tlvProfile2ApRadioAdvancedCapabilities::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvProfile2ApRadioAdvancedCapabilities::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sMacAddr); // radio_uid
    class_size += sizeof(sAdvancedRadioCapabilities); // advanced_radio_capabilities
    return class_size;
}

bool tlvProfile2ApRadioAdvancedCapabilities::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_PROFILE2_AP_RADIO_ADVANCED_CAPABILITIES;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_radio_uid = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_radio_uid->struct_init(); }
    m_advanced_radio_capabilities = reinterpret_cast<sAdvancedRadioCapabilities*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sAdvancedRadioCapabilities))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sAdvancedRadioCapabilities); }
    if (!m_parse__) { m_advanced_radio_capabilities->struct_init(); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_PROFILE2_AP_RADIO_ADVANCED_CAPABILITIES) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_PROFILE2_AP_RADIO_ADVANCED_CAPABILITIES) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


