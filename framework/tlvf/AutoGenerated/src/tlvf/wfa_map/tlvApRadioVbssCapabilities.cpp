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

#include <tlvf/wfa_map/tlvApRadioVbssCapabilities.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

ApRadioVbssCapabilities::ApRadioVbssCapabilities(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
ApRadioVbssCapabilities::ApRadioVbssCapabilities(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
ApRadioVbssCapabilities::~ApRadioVbssCapabilities() {
}
const eTlvTypeMap& ApRadioVbssCapabilities::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& ApRadioVbssCapabilities::length() {
    return (const uint16_t&)(*m_length);
}

const eVirtualBssSubtype& ApRadioVbssCapabilities::subtype() {
    return (const eVirtualBssSubtype&)(*m_subtype);
}

sMacAddr& ApRadioVbssCapabilities::radio_uid() {
    return (sMacAddr&)(*m_radio_uid);
}

uint8_t& ApRadioVbssCapabilities::max_vbss() {
    return (uint8_t&)(*m_max_vbss);
}

ApRadioVbssCapabilities::sVbssSettings& ApRadioVbssCapabilities::vbss_settings() {
    return (ApRadioVbssCapabilities::sVbssSettings&)(*m_vbss_settings);
}

sMacAddr& ApRadioVbssCapabilities::fixed_bits_mask() {
    return (sMacAddr&)(*m_fixed_bits_mask);
}

sMacAddr& ApRadioVbssCapabilities::fixed_bits_value() {
    return (sMacAddr&)(*m_fixed_bits_value);
}

void ApRadioVbssCapabilities::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_subtype));
    m_radio_uid->struct_swap();
    m_vbss_settings->struct_swap();
    m_fixed_bits_mask->struct_swap();
    m_fixed_bits_value->struct_swap();
}

bool ApRadioVbssCapabilities::finalize()
{
    return finalizeWithLength(m_length);
}

size_t ApRadioVbssCapabilities::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(eVirtualBssSubtype); // subtype
    class_size += sizeof(sMacAddr); // radio_uid
    class_size += sizeof(uint8_t); // max_vbss
    class_size += sizeof(ApRadioVbssCapabilities::sVbssSettings); // vbss_settings
    class_size += sizeof(sMacAddr); // fixed_bits_mask
    class_size += sizeof(sMacAddr); // fixed_bits_value
    return class_size;
}

bool ApRadioVbssCapabilities::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_VIRTUAL_BSS;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_subtype = reinterpret_cast<eVirtualBssSubtype*>(m_buff_ptr__);
    if (!m_parse__) *m_subtype = eVirtualBssSubtype::AP_RADIO_VBSS_CAPABILITIES;
    if (!buffPtrIncrementSafe(sizeof(eVirtualBssSubtype))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(eVirtualBssSubtype); }
    m_radio_uid = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_radio_uid->struct_init(); }
    m_max_vbss = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_vbss_settings = reinterpret_cast<ApRadioVbssCapabilities::sVbssSettings*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(ApRadioVbssCapabilities::sVbssSettings))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(ApRadioVbssCapabilities::sVbssSettings); }
    if (!m_parse__) { m_vbss_settings->struct_init(); }
    m_fixed_bits_mask = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_fixed_bits_mask->struct_init(); }
    m_fixed_bits_value = reinterpret_cast<sMacAddr*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sMacAddr))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sMacAddr); }
    if (!m_parse__) { m_fixed_bits_value->struct_init(); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_VIRTUAL_BSS) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_VIRTUAL_BSS) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


