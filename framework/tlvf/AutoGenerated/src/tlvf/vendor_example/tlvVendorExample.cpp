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

#include <tlvf/vendor_example/tlvVendorExample.h>
#include <tlvf/tlvflogging.h>

using namespace vendor_example;

tlvVendorExample::tlvVendorExample(uint8_t* buff, size_t buff_len, bool parse) :
    BaseClass(buff, buff_len, parse) {
    m_init_succeeded = init();
}
tlvVendorExample::tlvVendorExample(std::shared_ptr<BaseClass> base, bool parse) :
BaseClass(base->getBuffPtr(), base->getBuffRemainingBytes(), parse){
    m_init_succeeded = init();
}
tlvVendorExample::~tlvVendorExample() {
}
const eVendorExampleTlvTypeMap& tlvVendorExample::type() {
    return (const eVendorExampleTlvTypeMap&)(*m_type);
}

const uint16_t& tlvVendorExample::length() {
    return (const uint16_t&)(*m_length);
}

sVendorOUI& tlvVendorExample::vendor_oui() {
    return (sVendorOUI&)(*m_vendor_oui);
}

void tlvVendorExample::class_swap()
{
    tlvf_swap(16, reinterpret_cast<uint8_t*>(m_length));
    m_vendor_oui->struct_swap();
}

bool tlvVendorExample::finalize()
{
    return finalizeWithLength(m_length);
}

size_t tlvVendorExample::get_initial_size()
{
    size_t class_size = 0;
    class_size += sizeof(eVendorExampleTlvTypeMap); // type
    class_size += sizeof(uint16_t); // length
    class_size += sizeof(sVendorOUI); // vendor_oui
    return class_size;
}

bool tlvVendorExample::init()
{
    if (getBuffRemainingBytes() < get_initial_size()) {
        TLVF_LOG(ERROR) << "Not enough available space on buffer. Class init failed";
        return false;
    }
    m_type = reinterpret_cast<eVendorExampleTlvTypeMap*>(m_buff_ptr__);
    if (!m_parse__) *m_type = eVendorExampleTlvTypeMap::TLV_VENDOR_SPECIFIC;
    if (!buffPtrIncrementSafe(sizeof(eVendorExampleTlvTypeMap))) {
        return false;
    }
    m_length = reinterpret_cast<uint16_t*>(m_buff_ptr__);
    if (!m_parse__) *m_length = 0;
    if (!buffPtrIncrementSafe(sizeof(uint16_t))) {
        return false;
    }
    m_vendor_oui = reinterpret_cast<sVendorOUI*>(m_buff_ptr__);
    if (!buffPtrIncrementSafe(sizeof(sVendorOUI))) {
        return false;
    }
    if(m_length && !m_parse__){ (*m_length) += sizeof(sVendorOUI); }
    if (!m_parse__) { m_vendor_oui->struct_init(); }
    if (m_parse__) { class_swap(); }
    if (m_parse__) {
        if (*m_type != eVendorExampleTlvTypeMap::TLV_VENDOR_SPECIFIC) {
            TLVF_LOG(ERROR) << "TLV type mismatch. Expected value: " << int(eVendorExampleTlvTypeMap::TLV_VENDOR_SPECIFIC) << ", received value: " << int(*m_type);
            return false;
        }
    }
    return true;
}


