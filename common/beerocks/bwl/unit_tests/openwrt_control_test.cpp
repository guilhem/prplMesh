/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../nl80211/hostapd_control.h"
#include <cassert>

using namespace bwl::nl80211;

int main()
{
    for (auto cmd : {"STATUS", "PING", "GET_CONFIG", "STA-FIRST", "STA-NEXT 02:00:00:00:00:01",
                     "STA 02:00:00:00:00:01", "REQ_BEACON 02:00:00:00:00:01 req_mode=00 5101",
                     "POLL_STA 02:00:00:00:00:01", "DEAUTHENTICATE 02:00:00:00:00:01 tx=0",
                     "BSS_TM_REQ 02:00:00:00:00:01 pref=1 neighbor=02:00:00:00:00:02,3,131,5,0,0301ff"}) {
        assert(allowed_control_request(cmd));
    }
    for (auto cmd : {"UPDATE ", "RELOAD", "ENABLE", "DISABLE", "SET channel 44", "CHAN_SWITCH 5 5220",
                     "ADD bss_config=phy0", "REMOVE phy0-ap1", "WPS_PBC", "REASSOCIATE",
                     "ADD_NETWORK", "SET_NETWORK", "DENY_ACL ADD_MAC 02:00:00:00:00:01",
                     "DEAUTHENTICATE 02:00:00:00:00:01", "DISASSOCIATE 02:00:00:00:00:01",
                     "DEAUTHENTICATE 02:00:00:00:00:01 tx=1",
                     "DEAUTHENTICATE 02:00:00:00:00:01 reason=1 tx=0",
                     "DEAUTHENTICATE 02:00:00:00:00:01 tx=0 test=1",
                     "DEAUTHENTICATE ff:ff:ff:ff:ff:ff tx=0",
                     "DEAUTHENTICATE 03:00:00:00:00:01 tx=0",
                     "DEAUTHENTICATE 02:00:00:00:00-01 tx=0", "DEAUTHENTICATE tx=0",
                     "POLL_STA ff:ff:ff:ff:ff:ff", "POLL_STA 02:00:00:00:00:01 x", "POLL_STA ",
                     "BSS_TM_REQ 02:00:00:00:00:01 disassoc_imminent=1",
                     "BSS_TM_REQ 02:00:00:00:00:01 disassoc_timer=10",
                     "BSS_TM_REQ 02:00:00:00:00:01 abridged=1",
                     "BSS_TM_REQ 02:00:00:00:00:01 bss_term=0,20", "STA 02:00:00:00:00:01\nUPDATE",
                     "STATUS extra", "GET_NETWORK 0 psk", "UNKNOWN"}) {
        assert(!allowed_control_request(cmd));
    }
    assert(!allowed_control_request(std::string("STA a\0b", 7)));

    assert(silent_for("3020", 3000));
    assert(silent_for("250000", 3000));
    // An answer received as the probe left reads as 3000, or 3010 after rounding.
    for (auto active : {"0", "2999", "3000", "3010", "", "-1", "4000 ", "x"}) {
        assert(!silent_for(active, 3000));
    }

    // An SSID may contain '='. Only exact SSID and BSSID matches are eligible.
    const std::string bssid = "02:00:00:00:00:01";
    const std::string ssid  = "home=a";
    auto profile = [&](std::string akm, std::string cipher = "CCMP",
                       std::string group = "CCMP", std::string wpa = "2") {
        auto body = "bssid=" + bssid + "\nssid=" + ssid + "\nmulti_ap=3\nwpa=" + wpa +
                    "\nkey_mgmt=" + akm + "\ngroup_cipher=" + group +
                    "\nrsn_pairwise_cipher=" + cipher + "\n";
        return read_bss_profile(&body[0], bssid, ssid);
    };
    assert(profile("SAE").sae_mode == 1);
    assert(profile("SAE ").multi_ap == 3);
    assert(profile("SAE FT-SAE SAE-EXT-KEY ", "CCMP ").sae_mode == 1);
    assert(profile("WPA-PSK SAE").sae_mode == 2);
    assert(profile("SAE WPA-PSK FT-PSK").sae_mode == 2);
    assert(profile("WPA-PSK").sae_mode == 0);
    assert(profile("SAE-EXT-KEY").sae_mode == 0);
    assert(profile("NOT-SAE").sae_mode == 0);
    assert(profile("WPA-EAP SAE").sae_mode == 0);
    assert(profile("SAE", "CCMP-256").sae_mode == 0);
    assert(profile("SAE", "CCMP TKIP").sae_mode == 0);
    assert(profile("SAE", "CCMP", "TKIP").sae_mode == 0);
    assert(profile("SAE", "CCMP", "CCMP", "3").sae_mode == 0);
    char stale[] = "bssid=02:00:00:00:00:02\nssid=home=a\nwpa=2\nkey_mgmt=SAE\n"
                   "group_cipher=CCMP\nrsn_pairwise_cipher=CCMP\n";
    assert(read_bss_profile(stale, bssid, ssid).sae_mode == 0);
    char missing[] = "bssid=02:00:00:00:00:01\nssid=home=a\n";
    assert(read_bss_profile(missing, bssid, ssid).sae_mode == 0);
}
