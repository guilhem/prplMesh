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

#include <tlvf/ieee_1905_1/tlvLinkMetricResultCode.h>
#include <tlvf/tlvflogging.h>

using namespace ieee1905_1;

tlvLinkMetricResultCode::tlvLinkMetricResultCode(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvLinkMetricResultCode::tlvLinkMetricResultCode(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvLinkMetricResultCode::~tlvLinkMetricResultCode() {
}
const eTlvType& tlvLinkMetricResultCode::type() {
    return (const eTlvType&)(*m_type);
}

const uint16_t& tlvLinkMetricResultCode::length() {
    return (const uint16_t&)(*m_length);
}

tlvLinkMetricResultCode::eValue& tlvLinkMetricResultCode::value() {
    return (eValue&)(*m_value);
}

void tlvLinkMetricResultCode::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    tlvf_swap(8*sizeof(eValue), reinterpret_cast<uint8_t*>(m_value));
}

bool tlvLinkMetricResultCode::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvLinkMetricResultCode::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eTlvType); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(eValue); // value
    return class_size;
}

bool tlvLinkMetricResultCode::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eTlvType*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eTlvType::TLV_LINK_METRIC_RESULT_CODE;
    if (!buffPtrIncrementSafe(sizeof(eTlvType))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_value = reinterpret_cast<eValue*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(eValue))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(eValue); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eTlvType::TLV_LINK_METRIC_RESULT_CODE) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eTlvType::TLV_LINK_METRIC_RESULT_CODE) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


