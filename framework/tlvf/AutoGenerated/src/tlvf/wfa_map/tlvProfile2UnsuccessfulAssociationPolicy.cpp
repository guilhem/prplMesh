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

#include <tlvf/wfa_map/tlvProfile2UnsuccessfulAssociationPolicy.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvProfile2UnsuccessfulAssociationPolicy::tlvProfile2UnsuccessfulAssociationPolicy(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvProfile2UnsuccessfulAssociationPolicy::tlvProfile2UnsuccessfulAssociationPolicy(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvProfile2UnsuccessfulAssociationPolicy::~tlvProfile2UnsuccessfulAssociationPolicy() {
}
const eTlvTypeMap& tlvProfile2UnsuccessfulAssociationPolicy::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvProfile2UnsuccessfulAssociationPolicy::length() {
    return (const uint16_t&)(*m_length);
}

tlvProfile2UnsuccessfulAssociationPolicy::sUnsuccessfulAssociations& tlvProfile2UnsuccessfulAssociationPolicy::report_unsuccessful_associations() {
    return (sUnsuccessfulAssociations&)(*m_report_unsuccessful_associations);
}

uint32_t& tlvProfile2UnsuccessfulAssociationPolicy::maximum_reporting_rate() {
    return (uint32_t&)(*m_maximum_reporting_rate);
}

void tlvProfile2UnsuccessfulAssociationPolicy::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_report_unsuccessful_associations->struct_swap();
    tlvf_swap(32, reinterpret_cast<uint8_t*>(m_maximum_reporting_rate));
}

bool tlvProfile2UnsuccessfulAssociationPolicy::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvProfile2UnsuccessfulAssociationPolicy::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sUnsuccessfulAssociations); // report_unsuccessful_associations
    class_size += sizeof(uint32_t); // maximum_reporting_rate
    return class_size;
}

bool tlvProfile2UnsuccessfulAssociationPolicy::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_PROFILE2_UNSUCCESSFUL_ASSOCIATION_POLICY;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_report_unsuccessful_associations = reinterpret_cast<sUnsuccessfulAssociations*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sUnsuccessfulAssociations))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sUnsuccessfulAssociations); }
    if (!m_parse__) { m_report_unsuccessful_associations->struct_init(); }
    m_maximum_reporting_rate = reinterpret_cast<uint32_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint32_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint32_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_PROFILE2_UNSUCCESSFUL_ASSOCIATION_POLICY) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_PROFILE2_UNSUCCESSFUL_ASSOCIATION_POLICY) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


