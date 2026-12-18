/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "bwl/nl80211_client.h"

namespace bwl {

bool nl80211_client::SurveyInfo::get_channel_utilization(uint8_t &channel_utilization) const
{
    channel_utilization = 0;

    /**
     * TODO: Calculate channel utilization for the primary channel #1312
     *
     * According to 802.11 spec section 9.4.2.28: "When more than one channel is in use for the
     * BSS, the Channel Utilization field value is calculated only for the primary channel".
     *
     * For simplicity, if there is more than one channel in use, currently we take the first
     * channel found as the primary channel.
     *
     * A more elaborate solution shall correctly identify which is the primary channel.
     */
    auto it =
        std::find_if(data.begin(), data.end(), [](const sChannelSurveyInfo &channel_survey_info) {
            return channel_survey_info.in_use;
        });

    /**
     * No channel in use, no data available
     */
    if (it == data.end()) {
        return false;
    }

    auto survey_info = *it;

    /**
     * No data available
     */
    if (0 == survey_info.time_on_ms) {
        return false;
    }

    /**
     * This should never happen but if it does, then return error
     */
    if (survey_info.time_busy_ms > survey_info.time_on_ms) {
        return false;
    }

    /**
     * The channel utilization is defined as the percentage of time, linearly scaled with 255
     * representing 100%, that the AP sensed the medium was busy.
     */
    channel_utilization = (survey_info.time_busy_ms * UINT8_MAX) / survey_info.time_on_ms;

    return true;
}

uint8_t nl80211_client::SurveyInfo::sample_utilization(sChannelSurveyInfo &previous) const
{
    const auto it = std::find_if(data.begin(), data.end(),
                                 [](const sChannelSurveyInfo &s) { return s.in_use; });
    if (it == data.end() || !it->frequency_mhz || !it->time_on_ms ||
        it->time_busy_ms > it->time_on_ms) {
        previous = {};
        return 0;
    }
    const auto last = previous;
    previous        = *it;
    if (it->frequency_mhz != last.frequency_mhz || it->time_on_ms <= last.time_on_ms ||
        it->time_busy_ms < last.time_busy_ms) {
        return 0;
    }

    const auto busy = it->time_busy_ms - last.time_busy_ms;
    const auto on   = it->time_on_ms - last.time_on_ms;
    if (!busy || busy > on) {
        return 0;
    }
    // Steering treats zero as unknown, even when a quiet channel was briefly busy.
    return std::max<uint64_t>(1, (busy * UINT8_MAX) / on);
}

} // namespace bwl
