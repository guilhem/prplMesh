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

#include <tlvf/wfa_map/tlvDscpMappingTable.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvDscpMappingTable::tlvDscpMappingTable(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvDscpMappingTable::tlvDscpMappingTable(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvDscpMappingTable::~tlvDscpMappingTable() {
}
const eTlvTypeMap& tlvDscpMappingTable::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvDscpMappingTable::length() {
    return (const uint16_t&)(*m_length);
}

uint8_t* tlvDscpMappingTable::dscp_pcp_mapping(size_t idx) {
    if ( (m_dscp_pcp_mapping_idx__ == 0) || (m_dscp_pcp_mapping_idx__ <= idx) ) {
        TLVF_LOG(ERROR) << "Requested index is greater than the number of available entries";
        return nullptr;
    }
    return &(m_dscp_pcp_mapping[idx]);
}

bool tlvDscpMappingTable::set_dscp_pcp_mapping(const void* buffer, size_t size) {
    if (buffer == nullptr) {
        TLVF_LOG(WARNING) << "set_dscp_pcp_mapping received a null pointer.";
        return false;
    }
    if (size > 64) {
        TLVF_LOG(ERROR) << "Received buffer size is smaller than buffer length";
        return false;
    }
    std::copy_n(reinterpret_cast<const uint8_t *>(buffer), size, m_dscp_pcp_mapping);
    return true;
}
void tlvDscpMappingTable::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
}

bool tlvDscpMappingTable::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvDscpMappingTable::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += 64 * sizeof(uint8_t); // dscp_pcp_mapping
    return class_size;
}

bool tlvDscpMappingTable::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_DSCP_MAPPING_TABLE;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_dscp_pcp_mapping = reinterpret_cast<uint8_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint8_t) * (64))) {
        return false;
    }
    m_dscp_pcp_mapping_idx__  = 64;
    if (!m_parse__) {
        if (m_length) { (*m_length) += (sizeof(uint8_t) * 64); }
    }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_DSCP_MAPPING_TABLE) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_DSCP_MAPPING_TABLE) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


