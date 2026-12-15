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

#include <tlvf/wfa_map/tlvTriggerChannelSwitchAnnouncement.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

TriggerChannelSwitchAnnouncement::TriggerChannelSwitchAnnouncement(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
TriggerChannelSwitchAnnouncement::TriggerChannelSwitchAnnouncement(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
TriggerChannelSwitchAnnouncement::~TriggerChannelSwitchAnnouncement() {
}
const eTlvTypeMap& TriggerChannelSwitchAnnouncement::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& TriggerChannelSwitchAnnouncement::length() {
    return (const uint16_t&)(*m_length);
}

const eVirtualBssSubtype& TriggerChannelSwitchAnnouncement::subtype() {
    return (const eVirtualBssSubtype&)(*m_subtype);
}

uint8_t& TriggerChannelSwitchAnnouncement::csa_channel() {
    return (uint8_t&)(*m_csa_channel);
}

uint8_t& TriggerChannelSwitchAnnouncement::opclass() {
    return (uint8_t&)(*m_opclass);
}

void TriggerChannelSwitchAnnouncement::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_subtype));
}

bool TriggerChannelSwitchAnnouncement::finalize()
{
    return finalizeWithLength(m_length);
}

size_t TriggerChannelSwitchAnnouncement::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(eVirtualBssSubtype); // subtype
    class_size += sizeof(uint8_t); // csa_channel
    class_size += sizeof(uint8_t); // opclass
    return class_size;
}

bool TriggerChannelSwitchAnnouncement::init()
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
    if (!m_parse__) *m_subtype = eVirtualBssSubtype::TRIGGER_CHANNEL_SWITCH_ANNOUNCEMENT;
    if (!buffPtrIncrementSafe(sizeof(eVirtualBssSubtype))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(eVirtualBssSubtype); }
    m_csa_channel = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    m_opclass = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint8_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_VIRTUAL_BSS) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_VIRTUAL_BSS) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


