/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * SPDX-FileCopyrightText: 2016-2020 the prplMesh contributors (see AUTHORS.md)
 *
 * This code is subject to the terms of the BSD+Patent license.
 * See LICENSE file for more details.
 */

#include "ieee1905_transport.h"
#include <tlvf/ieee_1905_1/eMessageType.h>

#include <algorithm>
#include <arpa/inet.h>
#include <chrono>

#define ETHER_IS_SAME(addr1, addr2) (memcmp((addr1), (addr2), ETH_ALEN) == 0)

namespace beerocks {
namespace transport {

// Use transport messaging classes
using namespace beerocks::transport::messages;

static const uint8_t ieee1905_max_message_version = 0x00;
constexpr sMacAddr Ieee1905Transport::ieee1905_multicast_addr;
const std::set<uint16_t> Ieee1905Transport::Packet::reliable_multicast_msg_types = {
    static_cast<uint16_t>(ieee1905_1::eMessageType::TOPOLOGY_NOTIFICATION_MESSAGE),
    static_cast<uint16_t>(ieee1905_1::eMessageType::ASSOCIATION_STATUS_NOTIFICATION_MESSAGE)};

void Ieee1905Transport::update_neighbours(const Packet &packet)
{
    if (packet.ether_type != ETH_P_1905_1) {
        MAPF_WARN("Ignoring non-1905 packet");
        return;
    }
    if (packet.src_if_type != CmduRxMessage::IF_TYPE_NET) {
        MAPF_DBG("Ignoring packet from src_if_type " << int(packet.src_if_type));
        return;
    }

    auto now = std::chrono::steady_clock::now();

    // Start iterating on the neighbors map to delete aged neighbors if more than the time it will
    // take for the most aged neighbor to expire and non less than 1 seconds has passed since last
    // time entered here.
    if (now > removed_aged_neighbors_timeout_) {
        auto oldest_neighbor_wait_sec = kMaximumNeighbourAge;
        for (auto neigh = neighbors_map_.begin(); neigh != neighbors_map_.end();) {
            if (neigh->first != packet.src) {
                auto age =
                    std::chrono::duration_cast<std::chrono::seconds>(now - neigh->second.last_seen);
                if (age > kMaximumNeighbourAge) {
                    MAPF_INFO("Deleting aged out neighbor with AL MAC " << neigh->first);
                    neigh = neighbors_map_.erase(neigh);
                    continue;
                }
                auto diff_sec            = kMaximumNeighbourAge - age;
                oldest_neighbor_wait_sec = std::min(oldest_neighbor_wait_sec, diff_sec);
            }
            ++neigh;
        }
        constexpr uint8_t REMOVE_AGED_NEIGHBORS_CYCLES_SEC = 1;
        removed_aged_neighbors_timeout_ =
            now + std::max(oldest_neighbor_wait_sec,
                           std::chrono::seconds(REMOVE_AGED_NEIGHBORS_CYCLES_SEC));
    }

    // Add new neighbors
    auto neighbor_iter = neighbors_map_.find(packet.src);
    if (neighbor_iter == neighbors_map_.end()) {
        MAPF_INFO("Adding new neighbor with AL MAC " << packet.src);
        neighbors_map_.emplace(packet.src, ieee1905_neighbor{packet.src, packet.src_if_index, now});
    } else {
        // Update last seen for new / updated neighbors
        MAPF_DBG("Updating last seen for neighbor with AL MAC " << packet.src);
        neighbor_iter->second.last_seen = now;
        neighbor_iter->second.if_index  = packet.src_if_index;
    }
}

void Ieee1905Transport::handle_packet(Packet &packet)
{
    if (packet.ether_type != ETH_P_1905_1 || !verify_packet(packet)) {
        return;
    }
    if (packet.src_if_type == CmduRxMessage::IF_TYPE_NET) {
        receive_network_packet(packet);
    } else if (packet.src_if_type == CmduRxMessage::IF_TYPE_LOCAL_BUS) {
        transmit_local_packet(packet);
    }
}

// do some basic sanity checking on the packet
bool Ieee1905Transport::verify_packet(const Packet &packet)
{
    if (packet.ether_type == ETH_P_1905_1) {
        // verify minimum packet length (should at least contain an IEEE1905 header + End of Message TLV)
        if (packet.payload.iov_len < sizeof(Ieee1905CmduHeader) + 3) {
            MAPF_DBG("packet verification failed - IEEE1905 packet is too short: "
                     << (unsigned)packet.payload.iov_len << " bytes");

            return false;
        }

        Ieee1905CmduHeader *ch = reinterpret_cast<Ieee1905CmduHeader *>(packet.payload.iov_base);
        if (ch->messageVersion > ieee1905_max_message_version) {
            MAPF_DBG("packet verification failed - unsupported IEEE1905 messageVersion: "
                     << (unsigned)ch->messageVersion);

            return false;
        }

        if (ch->_reservedField0 != 0) {
            // don't drop packet - just print a warning message
            MAPF_DBG("packet verification warning - non zero IEEE1905 reservedField");
        }

        if ((ch->flags & 0x3F) != 0) {
            // don't drop packet - just print a warning message
            MAPF_DBG("packet verification warning - non zero IEEE1905 reservedField (flags): 0x"
                     << std::hex << ch->flags);
        }
    } else if (packet.ether_type == ETH_P_LLDP) {
        // not much to verify at this layer...
        // verify minimum packet length (should at least contain a single empty TLV)
        if (packet.payload.iov_len < 3) {
            MAPF_DBG("packet verification failed - LLDP packet is too short: "
                     << (unsigned)packet.payload.iov_len << " bytes");

            return false;
        }
    } else {
        // this should never happen (due to packet filter)
        // This print is changed to debug in order to prevent log-flood on the platforms
        // TODO: change back to error-log-print once PPM-80 is merged
        MAPF_ERR("packet verification failed - unsupported etherType: 0x"
                 << std::hex << packet.ether_type << std::dec);

        return false;
    }

    return true;
}

void Ieee1905Transport::remove_packet_from_de_duplication_map(const Packet &packet)
{
    // search for entry matching packet
    DeDuplicationKey key;
    key.src         = packet.src;
    key.dst = packet.src_if_type == CmduRxMessage::IF_TYPE_NET && packet.is_reliable_multicast()
                  ? ieee1905_multicast_addr
                  : packet.dst;
    key.messageType = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->messageType;
    key.messageId   = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->messageId;
    key.fragmentId  = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->fragmentId;

    auto it = de_duplication_map_.find(key);
    if (it != de_duplication_map_.end()) {
        MAPF_DBG("Removing packet from de-duplication map:" << std::endl << packet);
        de_duplication_map_.erase(it);
    }
}

// Check if the specified packet is a duplicate (based on src address and messageId)
//
// return false iff the packet is duplicate
//
// A note about de-duplication: messageId's of received packets (for a specific source address) are a monotonously
// rising number - that is true, at least within a reasonable timeout. - i.e. they can go back upon wrap-around
// event or when a device reboots. Anyway we can safely assume that if two packets, with the same messageId, are
// received from a specific station are not a duplicate if some minimal duration of time has passed between them.
// This duration should be long enough to allow for any buffered/in-transit duplicate packets to be flushed; and
// should be short enough to handle the case when a device reboots (and reuses the same messageId).
//
// Since de-duplication happens before relaying - multicast duplicate packets will not be relayed. (duplicate
// unicast packets for other devices will be forwarded by the bridge interface).
//
bool Ieee1905Transport::de_duplicate_packet(Packet &packet)
{
    // only try to detect duplicate IEEE1905 packets
    if (packet.ether_type != ETH_P_1905_1) {
        MAPF_WARN("Ignoring non-1905 packet");
        return true;
    }

    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

    // de-duplication map aging - go over all entries and remove old ones
    for (auto it = de_duplication_map_.begin(); it != de_duplication_map_.end();) {
        auto &dupval = it->second;

        if (now > dupval.time + kMaximumDeDuplicationAge) {
            it = de_duplication_map_.erase(it);
        } else {
            ++it;
        }
    }

    // search for entry matching packet
    DeDuplicationKey key;
    key.src         = packet.src;
    key.dst = packet.src_if_type == CmduRxMessage::IF_TYPE_NET && packet.is_reliable_multicast()
                  ? ieee1905_multicast_addr
                  : packet.dst;
    key.messageType = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->messageType;
    key.messageId   = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->messageId;
    key.fragmentId  = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base)->fragmentId;

    auto it           = de_duplication_map_.find(key);
    bool is_duplicate = (it != de_duplication_map_.end());

    if (is_duplicate) {
        // this is a duplicate packet - update timestamp
        counters_[CounterId::DUPLICATE_PACKETS]++;
        auto &val = it->second;

        // A duplicate 1905 CMDU seen on a different ingress interface is a strong indication
        // that the same L2 traffic is reaching us through multiple paths. The transport can only
        // detect and drop the duplicate CMDU locally; loop mitigation must be handled by the
        // owner of the backhaul policy.
        if (packet.src_if_type == CmduRxMessage::IF_TYPE_NET && val.src_if_index != 0 &&
            val.src_if_index != packet.src_if_index) {
            MAPF_WARN("Duplicate 1905 CMDU received on different interfaces, possible L2 loop: "
                      << "first_if_index=" << val.src_if_index
                      << ", duplicate_if_index=" << packet.src_if_index << ", src=" << packet.src
                      << ", dst=" << packet.dst << ", message_type=" << ntohs(key.messageType)
                      << ", message_id=" << ntohs(key.messageId)
                      << ", fragment_id=" << int(key.fragmentId));

            // Publish an internal notification so policy owners can decide which forwarding path
            // should be disabled. Transport intentionally does not change interface state here.
            DuplicateCmduNotificationMessage notification;
            notification.metadata()->first_if_index     = val.src_if_index;
            notification.metadata()->duplicate_if_index = packet.src_if_index;
            notification.metadata()->src                = key.src;
            notification.metadata()->dst                = key.dst;
            notification.metadata()->message_type       = ntohs(key.messageType);
            notification.metadata()->message_id         = ntohs(key.messageId);
            notification.metadata()->fragment_id        = key.fragmentId;

            if (!m_broker->publish(notification)) {
                MAPF_ERR("failed to publish DuplicateCmduNotificationMessage to broker.");
            }
        }

        val.time = now;
    } else if (int(de_duplication_map_.size()) >= kMaximumDeDuplicationThreads) {
        // this is not really a duplicate but we cannot track it so it will be dropped now
        MAPF_WARN("too many de-duplication threads - dropping packet as duplicate");
        is_duplicate = true;
    } else {
        // this is not a duplicate packet - add new entry to the de-duplication map
        DeDuplicationValue val;

        val.time                 = now;
        val.src_if_index         = packet.src_if_index;
        de_duplication_map_[key] = val;
    }

    return !is_duplicate;
}

// see Ieee1905Defragmenter::defragment()
bool Ieee1905Transport::de_fragment_packet(Packet &packet)
{
    // only try to de-fragment IEEE1905 packets
    if (packet.ether_type != ETH_P_1905_1) {
        return true;
    }

    uint8_t *cmdu = reinterpret_cast<uint8_t *>(packet.payload.iov_base);
    size_t length = packet.payload.iov_len;
    if (!de_fragmenter_.defragment(packet.src, cmdu, length)) {
        return false;
    }

    packet.payload.iov_base = cmdu;
    packet.payload.iov_len  = length;
    return true;
}

// see ieee1905_fragment_cmdu()
bool Ieee1905Transport::fragment_and_send_packet_to_network_interface(unsigned int if_index,
                                                                      Packet &packet)
{
    // Fragment only after protection, including when relaying a reassembled group CMDU.
    LOG(DEBUG) << "send_packet_to_network_interface: packet.ether_type=" << std::hex
               << packet.ether_type << std::dec
               << ", packet.src_if_type=" << int(packet.src_if_type);
    if (packet.ether_type != ETH_P_1905_1 ||
        packet.payload.iov_len <= kIeee1905FragmentationThreashold + sizeof(Ieee1905CmduHeader)) {
        return send_packet_to_network_interface(if_index, packet);
    }

    // reuse most of the original packet metadata for all fragments (except for the payload iov)
    Packet fragment_packet = packet;

    return ieee1905_fragment_cmdu(
        reinterpret_cast<const uint8_t *>(packet.payload.iov_base), packet.payload.iov_len,
        [&](uint8_t *fragment, size_t fragment_length) {
            fragment_packet.payload.iov_base = fragment;
            fragment_packet.payload.iov_len  = fragment_length;
            return send_packet_to_network_interface(if_index, fragment_packet);
        });
}

static mesh_dpp::Mac as_mac(const uint8_t *address)
{
    mesh_dpp::Mac mac{};
    std::copy_n(address, ETH_ALEN, mac.begin());
    return mac;
}

void Ieee1905Transport::tick()
{
    auto now = std::chrono::steady_clock::now();
    if (link_ && !network_interfaces_.empty() && now >= next_tick_) {
        next_tick_ = now + std::chrono::milliseconds(500);
        link_->tick(send_dpp_);
    }
}

// Link owns the handshake and has already applied the protection policy.
void Ieee1905Transport::send_dpp(const mesh_dpp::Mac &dst, const mesh_dpp::Bytes &cmdu)
{
    if (cmdu.size() < sizeof(Ieee1905CmduHeader) + 3 || cmdu.size() > UINT16_MAX ||
        dst == as_mac(al_mac_addr_)) {
        return;
    }
    Packet wire;
    wire.src_if_type = CmduRxMessage::IF_TYPE_LOCAL_BUS;
    wire.ether_type  = ETH_P_1905_1;
    wire.src         = tlvf::mac_from_array(al_mac_addr_);
    wire.dst         = tlvf::mac_from_array(dst.data());
    // writev uses mutable iovecs but does not modify the supplied data.
    wire.payload = {const_cast<uint8_t *>(cmdu.data()), cmdu.size()};
    send_wire_packet(wire);
}

bool Ieee1905Transport::send_wire_packet(Packet &packet)
{
    const bool group = packet.dst == ieee1905_multicast_addr;
    // Topology Discovery can select a member by index with IF_TYPE_NONE.
    const bool specified = packet.dst_if_index != 0;
    bool sent = false;
    for (const auto &entry : network_interfaces_) {
        const auto &iface = entry.second;
        // Let the bridge deliver unicast. Multicast uses individual member
        // ports so a relayed CMDU never goes back out over the ingress port.
        if (!iface.fd || (!specified && iface.is_bridge == group)) {
            continue;
        }
        auto index = if_nametoindex(iface.ifname.c_str());
        if (!index || (specified && index != packet.dst_if_index) ||
            (packet.src_if_type == CmduRxMessage::IF_TYPE_NET && packet.src_if_index == index)) {
            continue;
        }
        if (fragment_and_send_packet_to_network_interface(index, packet)) {
            sent = true;
        }
    }
    return sent;
}

void Ieee1905Transport::receive_network_packet(Packet &packet)
{
    const bool group = packet.dst == ieee1905_multicast_addr;
    if (!link_ || ETHER_IS_SAME(al_mac_addr_, packet.src.oct) ||
        (!group && !ETHER_IS_SAME(al_mac_addr_, packet.dst.oct))) {
        return;
    }
    const size_t last_length = packet.payload.iov_len;
    if (!de_fragment_packet(packet)) {
        return;
    }

    auto *data = static_cast<uint8_t *>(packet.payload.iov_base);
    if (!ieee1905_trim_padding(data, packet.payload.iov_len, last_length)) {
        return;
    }
    mesh_dpp::Bytes plain(data, data + packet.payload.iov_len);
    if (!link_->receive(as_mac(packet.src.oct), as_mac(packet.dst.oct), plain, send_dpp_) ||
        plain.size() > Message::kMaxCmduLength || !de_duplicate_packet(packet)) {
        return;
    }

    // The AP-Autoconfiguration Response is a plaintext exception (§13.3.2).
    // Only authenticated messages may add or refresh a neighbor.
    auto *header = static_cast<Ieee1905CmduHeader *>(packet.payload.iov_base);
    if (ntohs(header->messageType) !=
        static_cast<uint16_t>(ieee1905_1::eMessageType::AP_AUTOCONFIGURATION_RESPONSE_MESSAGE)) {
        update_neighbours(packet);
    }
    if (group && header->GetRelayIndicator()) {
        // Preserve the original sender, MIC and group counter.
        send_wire_packet(packet);
    }
    Packet local = packet;
    local.payload = {plain.data(), plain.size()};
    // Only the pairwise protected BSS request proves ownership of the radios.
    std::array<uint8_t, 24> identity{};
    if (!group && ntohs(header->messageType) ==
                      static_cast<uint16_t>(ieee1905_1::eMessageType::BSS_CONFIGURATION_REQUEST_MESSAGE)) {
        identity = link_->agent_identity(as_mac(packet.src.oct));
    }
    if (!send_packet_to_broker(local, identity)) {
        remove_packet_from_de_duplication_map(packet);
    }
}

void Ieee1905Transport::transmit_local_packet(Packet &packet)
{
    if (!de_duplicate_packet(packet)) {
        return;
    }
    const bool group = packet.dst == ieee1905_multicast_addr;
    const bool local = packet.dst_if_type == CmduRxMessage::IF_TYPE_LOCAL_BUS ||
                       ETHER_IS_SAME(al_mac_addr_, packet.dst.oct) ||
                       std::any_of(network_interfaces_.begin(), network_interfaces_.end(),
                                   [&](const auto &entry) {
                                       return ETHER_IS_SAME(entry.second.addr, packet.dst.oct);
                                   });
    // The co-located controller and agent exchange CMDUs on the broker.
    // Send a separate, protected copy of a group CMDU to the network.
    const bool directed = packet.dst_if_type == CmduRxMessage::IF_TYPE_NET && packet.dst_if_index;
    if (local || (group && !directed)) {
        if (!send_packet_to_broker(packet)) {
            remove_packet_from_de_duplication_map(packet);
        }
    }
    if (local || !link_) {
        return;
    }
    const auto *data = static_cast<const uint8_t *>(packet.payload.iov_base);
    mesh_dpp::Bytes protected_cmdu(data, data + packet.payload.iov_len);
    if (group && packet.is_reliable_multicast()) {
        reinterpret_cast<Ieee1905CmduHeader *>(protected_cmdu.data())->SetRelayIndicator(true);
    }
    if (!link_->transmit(as_mac(al_mac_addr_), as_mac(packet.dst.oct), protected_cmdu)) {
        remove_packet_from_de_duplication_map(packet);
        return;
    }
    Packet wire = packet;
    wire.src = tlvf::mac_from_array(al_mac_addr_);
    wire.payload = {protected_cmdu.data(), protected_cmdu.size()};
    bool sent = send_wire_packet(wire);

    // EasyMesh §15.1: reliable copies use the same MID and group MIC.
    auto *header = static_cast<Ieee1905CmduHeader *>(wire.payload.iov_base);
    if (group && header->GetRelayIndicator() && wire.is_reliable_multicast()) {
        header->SetRelayIndicator(false);
        wire.dst_if_type = CmduRxMessage::IF_TYPE_NONE;
        wire.dst_if_index = 0;
        for (const auto &neighbor : neighbors_map_) {
            wire.dst = neighbor.second.al_mac;
            if (link_->active(as_mac(wire.dst.oct))) {
                sent |= send_wire_packet(wire);
            }
        }
    }
    if (!sent) {
        remove_packet_from_de_duplication_map(packet);
    }
}

std::ostream &Ieee1905Transport::Packet::print(std::ostream &os) const
{
    std::stringstream ss;

    ss << "ethernet header:" << std::endl;
    ss << "  dst        : " << dst << std::endl;
    ss << "  src        : " << src << std::endl;
    ss << "  ether_type : " << std::hex << std::setfill('0') << std::setw(4) << ether_type
       << std::endl;

    if (ether_type == ETH_P_1905_1) {
        Ieee1905CmduHeader *ch = static_cast<Ieee1905CmduHeader *>(payload.iov_base);
        ss << "  IEEE1905 header:" << std::endl;
        ss << "    messageVersion        : " << std::hex << std::setfill('0') << std::setw(2)
           << (unsigned)ch->messageVersion << std::endl;
        ss << "    messageType           : " << std::hex << std::setfill('0') << std::setw(4)
           << (unsigned)ntohs(ch->messageType) << std::endl;
        ss << "    messageId             : " << std::hex << std::setfill('0') << std::setw(4)
           << (unsigned)ntohs(ch->messageId) << std::endl;
        ss << "    fragmentId            : " << std::hex << std::setfill('0') << std::setw(2)
           << (unsigned)ch->fragmentId << std::endl;
        ss << "    lastFragmentIndicator : " << std::hex << std::setfill('0') << std::setw(1)
           << (unsigned)ch->GetLastFragmentIndicator() << std::endl;
        ss << "    relayIndicator        : " << std::hex << std::setfill('0') << std::setw(1)
           << (unsigned)ch->GetRelayIndicator() << std::endl;
    } else if (ether_type == ETH_P_LLDP) {
        ss << "  LLDP packet" << std::endl;
    }

    // dump payload
    if (payload.iov_base) {
        ss << "  payload:" << std::endl << "    ";
        uint8_t *p = (uint8_t *)payload.iov_base;
        for (size_t i = 0; i < payload.iov_len; i++) {
            ss << std::hex << std::setfill('0') << std::setw(2) << (unsigned)p[i] << " ";
            if (i % 16 == 15)
                ss << std::endl << "    ";
            else if (i % 8 == 7)
                ss << " ";
        }
    }

    return os << ss.str();
}

} // namespace transport
} // namespace beerocks
