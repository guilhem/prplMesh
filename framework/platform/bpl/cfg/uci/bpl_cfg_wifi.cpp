/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2022 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include <bpl/bpl_cfg.h>

#include "../../common/uci/bpl_uci.h"
#include "../../common/utils/utils.h"
#include "../../common/utils/utils_net.h"

#include "bpl_cfg_helper.h"
#include "bpl_cfg_uci.h"

#include <bcl/beerocks_string_utils.h>
#include <mapf/common/logger.h>
#include <mapf/common/utils.h>

using namespace mapf;

namespace beerocks {
namespace bpl {

int cfg_get_all_prplmesh_wifi_interfaces(BPL_WLAN_IFACE *interfaces, int *num_of_interfaces)
{
    if (!interfaces) {
        MAPF_ERR("cfg_get_all_prplmesh_wifi_interfaces: invalid input: interfaces is NULL");
        return RETURN_ERR;
    }
    if (!num_of_interfaces) {
        MAPF_ERR("cfg_get_all_prplmesh_wifi_interfaces: invalid input: num_of_interfaces is NULL");
        return RETURN_ERR;
    }
    if (*num_of_interfaces < 1) {
        MAPF_ERR(
            "cfg_get_all_prplmesh_wifi_interfaces: invalid input: max num_of_interfaces value < 1");
        return RETURN_ERR;
    }

    std::unordered_map<std::string, std::string> hostapd_ifaces;
    if (cfg_get_prplmesh_hostapd_ifaces(hostapd_ifaces) == RETURN_ERR) {
        MAPF_DBG("cfg_get_all_prplmesh_wifi_interfaces: failed to get avaliable interfaces");
        return RETURN_ERR;
    }

    if (*num_of_interfaces < (int)hostapd_ifaces.size()) {
        MAPF_ERR("cfg_get_all_prplmesh_wifi_interfaces: invalid input: max num_of_interfaces < "
                 "number of avaliable interfaces");
        return RETURN_ERR;
    }

    int iface_idx = 0;
    for (const auto &iface_iter : hostapd_ifaces) {
        // the `first` element of iface_iter is a string structured "radioN" where N represents the
        // given interface's index
        interfaces[iface_idx].radio_num = atoi(iface_iter.first.substr(5).c_str());
        strncpy_s(interfaces[iface_idx].ifname, IFNAMSIZ, iface_iter.second.c_str(), IFNAMSIZ - 1);
        iface_idx++;
    }

    *num_of_interfaces = iface_idx;

    return RETURN_OK;
}

int cfg_get_wifi_params(const std::string &iface, struct BPL_WLAN_PARAMS *wlan_params)
{
    if (!wlan_params) {
        MAPF_ERR("cfg_get_wifi_params: invalid input: wlan_params = " << intptr_t(wlan_params));
        return RETURN_ERR;
    }

    // The UCI "disabled" setting is optional, defaults to false if not present
    bool disabled = false;
    cfg_uci_get_wireless_bool(TYPE_RADIO, iface.c_str(), "disabled", &disabled);
    wlan_params->enabled = !disabled;

    if (cfg_uci_get_wireless_bool(TYPE_RADIO, iface.c_str(), "sub_band_dfs", &wlan_params->sub_band_dfs) ==
        RETURN_ERR) {
        // Failed to find "sub_band_dfs", set to to default value.
        wlan_params->sub_band_dfs = false;
    }

    // The UCI "channel" setting is not documented as optional, but for Intel
    // wireless (as probably for other drivers) it is. We do not want to
    // fail when wifi still works fine, so default to "auto" (0) and if
    // can't get the channel from UCI just move on.
    wlan_params->channel = 0;
    cfg_get_channel(iface, &wlan_params->channel);

    // country code
    char alpha_2[MAX_UCI_BUF_LEN] = {0};
    cfg_uci_get_wireless_from_ifname(TYPE_RADIO, iface.c_str(), "country", alpha_2);

    wlan_params->country_code[0] = alpha_2[0];
    wlan_params->country_code[1] = alpha_2[1];

    return RETURN_OK;
}

int cfg_get_wifi_universal_index(const std::string &iface, int &index)
{
    index = -1;
    return RETURN_OK;
}

bool bpl_cfg_get_mandatory_interfaces(std::string &mandatory_interfaces)
{
    mandatory_interfaces.clear();

    constexpr int MANDATORY_INTERFACES_SIZE = IFNAMSIZ * BPL_NUM_OF_INTERFACES + 1;
    char tmp_mandatory_interfaces[MANDATORY_INTERFACES_SIZE];

    if (cfg_get_prplmesh_param("mandatory_interfaces", tmp_mandatory_interfaces,
                               MANDATORY_INTERFACES_SIZE) < 0) {
        LOG(DEBUG) << "Optional parameter mandatory_interfaces doesn't exist";
        return true;
    }

    mandatory_interfaces = std::string(tmp_mandatory_interfaces);

    return true;
}

bool bpl_cfg_get_wpa_supplicant_ctrl_path(const std::string &iface, std::string &wpa_ctrl_path)
{
    const char *path{"/var/run/wpa_supplicant/"};
    wpa_ctrl_path = path + iface;
    return true;
}

bool bpl_cfg_get_hostapd_ctrl_path(const std::string &iface, std::string &hostapd_ctrl_path)
{
    const char *path{"/var/run/hostapd/"};
    hostapd_ctrl_path = path + iface;
    return true;
}

int cfg_get_sta_iface(const std::string &iface, std::string &sta_iface)
{
    // Find the "prplmesh.wifi-device" section in UCI configuration for the given interface
    const std::string package_name = "prplmesh";
    const std::string section_type = "wifi-device";
    std::string section_name;
    if (!uci_find_section_by_option(package_name, section_type, "hostap_iface", iface,
                                    section_name)) {
        LOG(ERROR) << "Failed to find configuration section for interface " << iface;
        return RETURN_ERR;
    }

    if (section_name.empty()) {
        LOG(ERROR) << "Configuration for interface " << iface << " not found";
        return RETURN_ERR;
    }

    // Get the name of the STA interface for the given Host AP interface
    std::string option_value;
    if (!uci_get_option(package_name, section_type, section_name, "sta_iface", option_value)) {
        LOG(ERROR) << "Failed to get STA interface for Host AP interface " << iface;
        return RETURN_ERR;
    }

    sta_iface = std::move(option_value);

    return RETURN_OK;
}

int cfg_get_hostap_iface(int32_t radio_num, std::string &hostap_iface)
{
    if (radio_num < 0) {
        MAPF_ERR("cfg_get_hostap_iface: invalid input: radio_num < 0");
        return RETURN_ERR;
    }

    char iface_c_str[IFNAMSIZ] = {0};
    auto result = cfg_get_prplmesh_radio_param(radio_num, "hostap_iface", iface_c_str, IFNAMSIZ);
    if (result != RETURN_OK) {
        hostap_iface.clear();
        return result;
    }
    hostap_iface = std::string(iface_c_str);
    return result;
}

bool bpl_cfg_get_monitored_BSSs_by_radio_iface(const std::string &iface,
                                               std::set<std::string> &monitored_BSSs)
{
    // To get the correct VAP list for a given interface name, we first need to get all the
    // avaliable ifaces in relation to their sections.
    // Key: Section, Value: Radio iface
    std::unordered_map<std::string, std::string> radio_ifaces;
    if (cfg_get_prplmesh_hostapd_ifaces(radio_ifaces) == RETURN_ERR) {
        LOG(ERROR) << "Failed to get avaliable interfaces!";
        return false;
    }
    // Iterate over the interface names to find the matching section
    const auto it = std::find_if(radio_ifaces.begin(), radio_ifaces.end(),
                                 [&iface](std::pair<std::string, std::string> const &item) {
                                     return (item.second == iface);
                                 });
    if (it == radio_ifaces.end()) {
        LOG(ERROR) << "Failed to find matching iface " << iface;
        return false;
    }
    // Once the correct section is found we can get the monitored_bsss option.
    const std::string package_name = "prplmesh";
    const std::string section_type = "wifi-device";
    const std::string option_name  = "hostap_iface_monitor_vaps";
    std::string monitored_bsss;
    if (!uci_get_option(package_name, section_type, (*it).first, option_name, monitored_bsss)) {
        LOG(DEBUG) << "Failed to get 'hostap_iface_monitor_vaps' from section " << (*it).first;
        return true;
    }
    // the monitored_bsss option is a list seperated by the ',' delimiter
    auto monitored_BSSs_vec = beerocks::string_utils::str_split(monitored_bsss, ',');
    monitored_BSSs =
        std::move(std::set<std::string>(monitored_BSSs_vec.begin(), monitored_BSSs_vec.end()));
    return true;
    // break monitor vaps to vector
}

} // namespace bpl
} // namespace beerocks
