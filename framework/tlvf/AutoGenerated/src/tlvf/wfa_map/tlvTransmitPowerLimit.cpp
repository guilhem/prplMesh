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

#include <tlvf/wfa_map/tlvTransmitPowerLimit.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvTransmitPowerLimit::tlvTransmitPowerLimit(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvTransmitPowerLimit::tlvTransmitPowerLimit(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvTransmitPowerLimit::~tlvTransmitPowerLimit() {
}
const eTlvTypeMap& tlvTransmitPowerLimit::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvTransmitPowerLimit::length() {
    return (const uint16_t&)(*m_length);
}

sMacAddr& tlvTransmitPowerLimit::radio_uid() {
    return (sMacAddr&)(*m_radio_uid);
}

int8_t& tlvTransmitPowerLimit::transmit_power_limit_dbm() {
    return (int8_t&)(*m_transmit_power_limit_dbm);
}

void tlvTransmitPowerLimit::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_radio_uid->struct_swap();
}

bool tlvTransmitPowerLimit::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvTransmitPowerLimit::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sMacAddr); // radio_uid
    class_size += sizeof(int8_t); // transmit_power_limit_dbm
    return class_size;
}

bool tlvTransmitPowerLimit::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_TRANSMIT_POWER_LIMIT;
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
    m_transmit_power_limit_dbm = reinterpret_cast<int8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(int8_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(int8_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_TRANSMIT_POWER_LIMIT) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_TRANSMIT_POWER_LIMIT) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


