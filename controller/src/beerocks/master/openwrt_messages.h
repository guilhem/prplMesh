// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <bcl/son/dpp_bss.h>
#include <bcl/son/steering_config.h>
#include <tlvf/CmduMessageRx.h>
#include <tlvf/CmduMessageTx.h>
#include <tlvf/ieee_1905_1/tlvAlMacAddress.h>
#include <tlvf/ieee_1905_1/tlvWsc.h>
#include <tlvf/wfa_map/tlvAgentList.h>
#include <tlvf/wfa_map/tlvBssConfigurationReport.h>
#include <tlvf/wfa_map/tlvBssConfigurationResponse.h>
#include <tlvf/wfa_map/tlvClientAssociationEvent.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

#include <unordered_set>
#include <vector>

namespace son {

inline bool matches_requested_radios(ieee1905_1::CmduMessageRx &rx,
                                     std::unordered_set<sMacAddr> remaining)
{
    auto reports = rx.getClassList<wfa_map::tlvBssConfigurationReport>();
    if (remaining.empty() || reports.size() != 1 ||
        reports.front()->number_of_reported_radios() != remaining.size()) {
        return false;
    }
    for (size_t i = 0; i < reports.front()->number_of_reported_radios(); ++i) {
        auto radio = reports.front()->radios(i);
        if (!std::get<0>(radio) || !remaining.erase(std::get<1>(radio).ruid())) {
            return false;
        }
    }
    return true;
}

inline bool build_agent_list(ieee1905_1::CmduMessageTx &cmdu_tx,
                             const std::vector<sMacAddr> &members)
{
    using List = wfa_map::tlvAgentList;
    if (members.empty() || members.size() > UINT8_MAX ||
        !cmdu_tx.create(0, ieee1905_1::eMessageType::AGENT_LIST_MESSAGE)) {
        return false;
    }
    auto list = cmdu_tx.addClass<List>();
    if (!list || !list->alloc_agents(members.size())) {
        return false;
    }
    for (size_t i = 0; i < members.size(); ++i) {
        auto entry = list->agents(i);
        if (!std::get<0>(entry)) {
            return false;
        }
        auto &member = std::get<1>(entry);
        member.al_mac           = members[i];
        member.multi_ap_profile = List::MULTIAP_PROFILE_3;
        member.security         = List::IEEE1905_ENABLED;
    }
    return true;
}

// DPP pairs a remote agent with the controller only, so it cannot authenticate
// the Topology Notification of another remote agent. Repeat the event as our own.
inline bool build_client_joined(ieee1905_1::CmduMessageTx &cmdu_tx, const sMacAddr &local,
                                const sMacAddr &client, const sMacAddr &bssid)
{
    using Event = wfa_map::tlvClientAssociationEvent;
    auto header = cmdu_tx.create(0, ieee1905_1::eMessageType::TOPOLOGY_NOTIFICATION_MESSAGE);
    if (!header) {
        return false;
    }
    // The transport drops a unicast CMDU that asks to be relayed.
    header->flags().relay_indicator = false;
    auto al    = cmdu_tx.addClass<ieee1905_1::tlvAlMacAddress>();
    auto event = cmdu_tx.addClass<Event>();
    if (!al || !event) {
        return false;
    }
    al->mac()                  = local;
    event->client_mac()        = client;
    event->bssid()             = bssid;
    event->association_event() = Event::CLIENT_HAS_JOINED_THE_BSS;
    return true;
}

inline bool allowed_controller_message(ieee1905_1::CmduMessageTx &cmdu_tx, bool scoring_enabled,
                                       uint16_t scoring_mid = 0,
                                       const std::unordered_set<sMacAddr> *pending_radios = nullptr)
{
    // Every controller task, including local management requests, shares this
    // egress. Only discovery, observation and voluntary transitions can leave it.
    using Message = ieee1905_1::eMessageType;
    if (cmdu_tx.getClass<ieee1905_1::tlvWsc>() ||
        cmdu_tx.getClass<ieee1905_1::tlvVendorSpecific>()) {
        return false;
    }
    switch (cmdu_tx.getMessageType()) {
    case Message::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE:
    case Message::TOPOLOGY_QUERY_MESSAGE:
    case Message::HIGHER_LAYER_QUERY_MESSAGE:
    case Message::LINK_METRIC_QUERY_MESSAGE:
    case Message::AP_CAPABILITY_QUERY_MESSAGE:
    case Message::CLIENT_CAPABILITY_QUERY_MESSAGE:
    case Message::BACKHAUL_STA_CAPABILITY_QUERY_MESSAGE:
    case Message::AP_METRICS_QUERY_MESSAGE:
    case Message::ASSOCIATED_STA_LINK_METRICS_QUERY_MESSAGE:
    case Message::UNASSOCIATED_STA_LINK_METRICS_QUERY_MESSAGE:
    case Message::BEACON_METRICS_QUERY_MESSAGE:
    case Message::ACK_MESSAGE:
        break;
    case Message::TOPOLOGY_NOTIFICATION_MESSAGE: {
        using Event = wfa_map::tlvClientAssociationEvent;
        auto al     = cmdu_tx.getClass<ieee1905_1::tlvAlMacAddress>();
        auto event  = cmdu_tx.getClass<Event>();
        return al && event && event->association_event() == Event::CLIENT_HAS_JOINED_THE_BSS &&
               !cmdu_tx.getCmduHeader()->flags().relay_indicator &&
               cmdu_tx.getMessageLength() ==
                   cmdu_tx.getCmduHeaderLength() + al->getLen() + event->getLen();
    }
    case Message::AGENT_LIST_MESSAGE: {
        auto list = cmdu_tx.getClass<wfa_map::tlvAgentList>();
        return list && list->number_of_agents() &&
               cmdu_tx.getMessageLength() == cmdu_tx.getCmduHeaderLength() + list->getLen();
    }
    case Message::BSS_CONFIGURATION_RESPONSE_MESSAGE: {
        // Only a null SSID without a BSSID per requested radio. A BSSID would request teardown.
        if (!pending_radios || pending_radios->empty()) {
            return false;
        }
        if (cmdu_tx.getMessageLength() != cmdu_tx.getCmduHeaderLength()) {
            return false;
        }
        // Build here so a caller cannot supply credentials, a BSSID or an extra TLV.
        for (const auto &ruid : *pending_radios) {
            auto object = cmdu_tx.addClass<wfa_map::tlvBssConfigurationResponse>();
            const auto json = beerocks::dpp_bss::no_config(ruid);
            if (!object || !object->set_dpp_configuration_object(json.data(), json.size())) {
                return false;
            }
        }
        return true;
    }
    case Message::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE: {
        auto policy = cmdu_tx.getClass<wfa_map::tlvMetricReportingPolicy>();
        return policy &&
               cmdu_tx.getMessageLength() == cmdu_tx.getCmduHeaderLength() + policy->getLen();
    }
    case Message::CLIENT_STEERING_REQUEST_MESSAGE: {
        auto request = cmdu_tx.getClass<wfa_map::tlvSteeringRequest>();
        // Only the scoring task registers an outgoing MID. A second steering TLV
        // (including Profile-2) cannot ride along with the validated mandate.
        if (!scoring_enabled || !scoring_mid || scoring_mid != cmdu_tx.getMessageId() ||
            !request || cmdu_tx.getMessageLength() != cmdu_tx.getCmduHeaderLength() + request->getLen() ||
            !valid_steering_mandate(*request)) {
            return false;
        }
        break;
    }
    default:
        return false;
    }

    return true;
}

} // namespace son
