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

#include <tlvf/wfa_map/tlvServicePrioritizationRule.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvServicePrioritizationRule::tlvServicePrioritizationRule(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvServicePrioritizationRule::tlvServicePrioritizationRule(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvServicePrioritizationRule::~tlvServicePrioritizationRule() {
}
const eTlvTypeMap& tlvServicePrioritizationRule::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvServicePrioritizationRule::length() {
    return (const uint16_t&)(*m_length);
}

tlvServicePrioritizationRule::sServicePrioritizationRule& tlvServicePrioritizationRule::rule_params() {
    return (sServicePrioritizationRule&)(*m_rule_params);
}

void tlvServicePrioritizationRule::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_rule_params->struct_swap();
}

bool tlvServicePrioritizationRule::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvServicePrioritizationRule::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sServicePrioritizationRule); // rule_params
    return class_size;
}

bool tlvServicePrioritizationRule::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_SERVICE_PRIORITIZATION_RULE;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_rule_params = reinterpret_cast<sServicePrioritizationRule*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sServicePrioritizationRule))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sServicePrioritizationRule); }
    if (!m_parse__) { m_rule_params->struct_init(); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_SERVICE_PRIORITIZATION_RULE) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_SERVICE_PRIORITIZATION_RULE) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


