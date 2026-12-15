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

#include <tlvf/wfa_map/tlvProfile2MetricCollectionInterval.h>
#include <tlvf/tlvflogging.h>

using namespace wfa_map;

tlvProfile2MetricCollectionInterval::tlvProfile2MetricCollectionInterval(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvProfile2MetricCollectionInterval::tlvProfile2MetricCollectionInterval(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvProfile2MetricCollectionInterval::~tlvProfile2MetricCollectionInterval() {
}
const eTlvTypeMap& tlvProfile2MetricCollectionInterval::type() {
    return (const eTlvTypeMap&)(*m_type);
}

const uint16_t& tlvProfile2MetricCollectionInterval::length() {
    return (const uint16_t&)(*m_length);
}

uint32_t& tlvProfile2MetricCollectionInterval::collection_interval() {
    return (uint32_t&)(*m_collection_interval);
}

void tlvProfile2MetricCollectionInterval::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(32, reinterpret_cast<uint8_t*>(m_collection_interval));
}

bool tlvProfile2MetricCollectionInterval::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvProfile2MetricCollectionInterval::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(uint32_t); // collection_interval
    return class_size;
}

bool tlvProfile2MetricCollectionInterval::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvTypeMap::TLV_PROFILE2_METRIC_COLLECTION_INTERVAL;
    if (!buffPtrIncrementSafe(sizeof(eTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_collection_interval = reinterpret_cast<uint32_t*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(uint32_t))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(uint32_t); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvTypeMap::TLV_PROFILE2_METRIC_COLLECTION_INTERVAL) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvTypeMap::TLV_PROFILE2_METRIC_COLLECTION_INTERVAL) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


