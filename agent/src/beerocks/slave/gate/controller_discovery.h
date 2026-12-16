/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2026 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#pragma once

#include <bcl/beerocks_defines.h>
#include <chrono>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/ieee_1905_1/tlvAutoconfigFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSearchedRole.h>
#include <tlvf/ieee_1905_1/tlvSupportedFreqBand.h>
#include <tlvf/ieee_1905_1/tlvSupportedRole.h>
#include <tlvf/wfa_map/tlv1905LayerSecurityCapability.h>
#include <tlvf/wfa_map/tlvControllerCapability.h>
#include <tlvf/wfa_map/tlvProfile2MultiApProfile.h>
#include <tlvf/wfa_map/tlvSearchedService.h>
#include <tlvf/wfa_map/tlvSupportedService.h>

namespace beerocks {
namespace gate {

// Only a unicast exchange proves that the controller still knows this agent.
// Periodic multicast discovery survives a controller restart and must not mask it.
inline bool controller_silent(std::chrono::steady_clock::time_point last_contact,
                              std::chrono::steady_clock::time_point now)
{
    return now - last_contact >= std::chrono::seconds(180);
}

// DPP authentication is handled by the transport. Search identifies a registrar
// for a band and never requests Wi-Fi credentials.
inline bool controller_search(ieee1905_1::CmduMessageTx &tx, uint16_t mid, const sMacAddr &al_mac,
                              eFreqType band, bool local_controller)
{
    using Band     = ieee1905_1::tlvAutoconfigFreqBand;
    using Role     = ieee1905_1::tlvSearchedRole;
    using Service  = wfa_map::tlvSupportedService;
    using Searched = wfa_map::tlvSearchedService;
    using Profile  = wfa_map::tlvProfile2MultiApProfile;
    if (!tx.create(mid, ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_SEARCH_MESSAGE)) {
        return false;
    }
    auto mac = tx.addClass<ieee1905_1::tlvAlMacAddress>();
    if (!mac) {
        return false;
    }
    mac->mac() = al_mac;
    auto role = tx.addClass<Role>();
    if (!role) {
        return false;
    }
    role->value() = Role::REGISTRAR;
    auto frequency = tx.addClass<Band>();
    if (!frequency) {
        return false;
    }
    switch (band) {
    case FREQ_24G:
        frequency->value() = Band::IEEE_802_11_2_4_GHZ;
        break;
    case FREQ_5G:
        frequency->value() = Band::IEEE_802_11_5_GHZ;
        break;
    case FREQ_6G:
        frequency->value() = Band::IEEE_802_11_6_GHZ;
        break;
    default:
        return false;
    }
    auto services = tx.addClass<Service>();
    if (!services || !services->alloc_supported_service_list(local_controller ? 2 : 1)) {
        return false;
    }
    std::get<1>(services->supported_service_list(0)) = Service::MULTI_AP_AGENT;
    if (local_controller) {
        std::get<1>(services->supported_service_list(1)) = Service::MULTI_AP_CONTROLLER;
    }
    auto sought = tx.addClass<Searched>();
    if (!sought || !sought->alloc_searched_service_list()) {
        return false;
    }
    std::get<1>(sought->searched_service_list(0)) = Searched::MULTI_AP_CONTROLLER;
    auto profile = tx.addClass<Profile>();
    if (!profile) {
        return false;
    }
    profile->profile() = Profile::MULTIAP_PROFILE_3;
    return true;
}

inline eFreqType controller_response_band(ieee1905_1::CmduMessageRx &rx)
{
    using Band    = ieee1905_1::tlvSupportedFreqBand;
    using Role    = ieee1905_1::tlvSupportedRole;
    using Service = wfa_map::tlvSupportedService;
    using Profile = wfa_map::tlvProfile2MultiApProfile;
    using Security = wfa_map::tlv1905LayerSecurityCapability;
    auto security = rx.getClass<Security>();
    auto role     = rx.getClass<Role>();
    auto profile  = rx.getClass<Profile>();
    auto band     = rx.getClass<Band>();
    auto services = rx.getClass<Service>();
    if (rx.getMessageType() != ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE ||
        !security || security->onboarding_protocol() != Security::IEEE1905_PROVISIONING_PROTOCOL ||
        security->mic_algorithm() != Security::HMAC_SHA256 ||
        security->encryption_algorithm() != Security::AES_SIV ||
        !rx.getClass<wfa_map::tlvControllerCapability>() ||
        !role || role->value() != Role::REGISTRAR || !profile ||
        profile->profile() != Profile::MULTIAP_PROFILE_3 || !band || !services) {
        return FREQ_UNKNOWN;
    }
    bool controller = false;
    for (size_t i = 0; i < services->supported_service_list_length(); ++i) {
        auto entry = services->supported_service_list(i);
        if (std::get<0>(entry) && std::get<1>(entry) == Service::MULTI_AP_CONTROLLER) {
            controller = true;
            break;
        }
    }
    if (!controller) {
        return FREQ_UNKNOWN;
    }
    switch (band->value()) {
    case Band::BAND_2_4G:
        return FREQ_24G;
    case Band::BAND_5G:
        return FREQ_5G;
    case Band::BAND_6G:
        return FREQ_6G;
    default:
        return FREQ_UNKNOWN;
    }
}

} // namespace gate
} // namespace beerocks
