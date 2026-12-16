// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

#include <beerocks/tlvf/beerocks_message.h>
#include <beerocks/tlvf/beerocks_message_control.h>
#include <tlvf/ieee_1905_1/tlvWsc.h>
#include <tlvf/wfa_map/tlvApRadioIdentifier.h>
#include <tlvf/wfa_map/tlvMetricReportingPolicy.h>
#include <tlvf/wfa_map/tlvSteeringRequest.h>

namespace son {

inline bool allowed_controller_message(ieee1905_1::CmduMessageTx &cmdu_tx, bool scoring_enabled)
{
    // Every controller task, including local management requests, shares this
    // egress. Only discovery, observation and voluntary transitions can leave it.
    using Message = ieee1905_1::eMessageType;
    switch (cmdu_tx.getMessageType()) {
    case Message::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE:
    case Message::AP_AUTOCONFIGURATION_RENEW_MESSAGE:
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
    case Message::AP_AUTOCONFIGURATION_WSC_MESSAGE: {
        auto header = beerocks::message_com::get_beerocks_header(cmdu_tx);
        return cmdu_tx.getClass<wfa_map::tlvApRadioIdentifier>() &&
               !cmdu_tx.getClass<ieee1905_1::tlvWsc>() && header &&
               header->action() == beerocks_message::ACTION_CONTROL &&
               header->action_op() == beerocks_message::ACTION_CONTROL_SLAVE_JOINED_RESPONSE;
    }
    case Message::MULTI_AP_POLICY_CONFIG_REQUEST_MESSAGE:
        if (!cmdu_tx.getClass<wfa_map::tlvMetricReportingPolicy>()) {
            return false;
        }
        break;
    case Message::CLIENT_STEERING_REQUEST_MESSAGE: {
        using Request = wfa_map::tlvSteeringRequest;
        auto request = cmdu_tx.getClass<Request>();
        if (!scoring_enabled || !request ||
            request->request_flags().request_mode != Request::REQUEST_IS_A_STEERING_OPPORTUNITY ||
            request->request_flags().btm_disassociation_imminent_bit ||
            request->request_flags().btm_abridged_bit || request->btm_disassociation_timer_ms()) {
            return false;
        }
        break;
    }
    case Message::VENDOR_SPECIFIC_MESSAGE: {
        auto header = beerocks::message_com::get_beerocks_header(cmdu_tx);
        if (!header || header->action() != beerocks_message::ACTION_CONTROL) {
            return false;
        }
        switch (header->action_op()) {
        case beerocks_message::ACTION_CONTROL_ARP_QUERY_REQUEST:
        case beerocks_message::ACTION_CONTROL_HOSTAP_STATS_MEASUREMENT_REQUEST:
        case beerocks_message::ACTION_CONTROL_CLIENT_START_MONITORING_REQUEST:
        case beerocks_message::ACTION_CONTROL_CLIENT_RX_RSSI_MEASUREMENT_REQUEST:
        case beerocks_message::ACTION_CONTROL_CLIENT_BEACON_11K_REQUEST:
            break;
        default:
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
