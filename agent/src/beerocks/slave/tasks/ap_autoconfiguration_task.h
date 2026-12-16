/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#ifndef _AP_AUTOCONFIGURATION_TASK_H_
#define _AP_AUTOCONFIGURATION_TASK_H_

#include "task.h"

#include <tlvf/CmduMessageTx.h>

#include <bcl/son/son_wireless_utils.h>
#include <unordered_set>

namespace beerocks {

// Forward declaration for Agent context saving
class slave_thread;

class ApAutoConfigurationTask : public Task {
public:
    ApAutoConfigurationTask(slave_thread &btl_ctx, ieee1905_1::CmduMessageTx &cmdu_tx);
    ~ApAutoConfigurationTask() {}

    void work() override;

    enum eEvent : uint8_t {
        INIT_TASK,
        START_AP_AUTOCONFIGURATION,
    };

    void handle_event(uint8_t event_enum_value, const void *event_obj) override;

    bool handle_cmdu(ieee1905_1::CmduMessageRx &cmdu_rx, uint32_t iface_index,
                     const sMacAddr &dst_mac, const sMacAddr &src_mac, int fd,
                     std::shared_ptr<beerocks_header> beerocks_header) override;

private:
    enum class State {
        IDLE,
        DISCOVER,
        WAIT_INVENTORY,
        WAIT_BSS_RESPONSE,
        WAIT_AGENT_LIST,
        OPERATIONAL,
    };

    State m_state = State::IDLE;
    std::chrono::steady_clock::time_point m_deadline{};
    std::unordered_set<std::string> m_pending_inventory;
    eFreqType m_band = FREQ_UNKNOWN;
    uint16_t m_mid = 0;
    unsigned m_attempts = 0;
    slave_thread &m_btl_ctx;
    ieee1905_1::CmduMessageTx &m_cmdu_tx;

    uint16_t next_mid();
    bool send_bss_request();
    void handle_controller_response(ieee1905_1::CmduMessageRx &rx, uint32_t iface_index,
                                    const sMacAddr &src_mac);
    void handle_multi_ap_policy_config_request(ieee1905_1::CmduMessageRx &cmdu_rx);
    bool handle_vendor_specific(ieee1905_1::CmduMessageRx &cmdu_rx, const sMacAddr &src_mac, int fd,
                                std::shared_ptr<beerocks_header> beerocks_header);
    void handle_vs_ap_enabled_notification(ieee1905_1::CmduMessageRx &cmdu_rx, int fd,
                                           std::shared_ptr<beerocks_header> beerocks_header);

    void handle_vs_vaps_list_update_notification(ieee1905_1::CmduMessageRx &cmdu_rx, int fd,
                                                 std::shared_ptr<beerocks_header> beerocks_header);
    bool send_ap_bss_info_update_request(const std::string &radio_iface);

    bool send_ap_connected_sta_notifications_request(const std::string &radio_iface);
};

} // namespace beerocks

#endif // _AP_AUTOCONFIGURATION_TASK_H_
