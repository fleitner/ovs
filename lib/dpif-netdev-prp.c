/*
 * Copyright (c) 2025 Open vSwitch contributors.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at:
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <config.h>
#include "dpif-netdev-prp.h"

#include "dp-packet.h"
#include "packets.h"
#include "prp.h"
#include "timeval.h"
#include "vlog.h"

VLOG_DEFINE_THIS_MODULE(dpif_netdev_prp);

void
dp_netdev_prp_port_init(struct dp_netdev_prp_port *prp_port)
{
    prp_init(&prp_port->prp);
    prp_port->enabled = false;
    prp_port->partner_port = ODPP_NONE;
    prp_port->lan_id = PRP_LAN_A;
}

void
dp_netdev_prp_port_destroy(struct dp_netdev_prp_port *prp_port)
{
    if (prp_port) {
        prp_destroy(&prp_port->prp);
        prp_port->enabled = false;
    }
}

enum prp_result
dp_netdev_prp_process_ingress(struct dp_netdev_prp_port *prp_port,
                              struct dp_packet *packet,
                              long long now)
{
    if (!dp_netdev_prp_port_enabled(prp_port)) {
        return PRP_RESULT_FORWARD;
    }

    /* Check if this is a supervision frame */
    if (dp_netdev_prp_is_supervision_frame(packet)) {
        prp_handle_supervision_frame(&prp_port->prp, packet, now);
        return PRP_RESULT_PROCESS_SUPERVISION;
    }

    /* Check if packet has PRP trailer */
    struct prp_rct rct;
    if (!prp_extract_rct(packet, &rct)) {
        /* Non-PRP frame, forward normally */
        return PRP_RESULT_FORWARD;
    }

    /* Validate LAN ID matches port configuration */
    if (ntohs(rct.lan_id) != prp_port->lan_id) {
        VLOG_WARN_RL(&rl, "PRP frame with incorrect LAN ID %d on port with LAN ID %d",
                     ntohs(rct.lan_id), prp_port->lan_id);
        prp_port->prp.stats.errors++;
        return PRP_RESULT_ERROR;
    }

    /* Check for duplicate */
    const struct eth_header *eth = dp_packet_eth(packet);
    if (!eth) {
        prp_port->prp.stats.errors++;
        return PRP_RESULT_ERROR;
    }

    uint16_t sequence_nr = ntohs(rct.sequence_nr);
    if (prp_is_duplicate(&prp_port->prp, &eth->eth_src, sequence_nr)) {
        prp_port->prp.stats.duplicates_discarded++;
        return PRP_RESULT_DUPLICATE;
    }

    /* Update duplicate discard table */
    prp_update_discard_table(&prp_port->prp, &eth->eth_src, sequence_nr, now);

    /* Remove PRP trailer before forwarding */
    if (prp_remove_trailer(packet, &rct) != 0) {
        prp_port->prp.stats.errors++;
        return PRP_RESULT_ERROR;
    }

    prp_port->prp.stats.frames_received++;
    prp_port->prp.stats.prp_frames_processed++;
    
    return PRP_RESULT_FORWARD;
}

int
dp_netdev_prp_process_egress(struct dp_netdev_prp_port *prp_port,
                             struct dp_packet *packet,
                             enum prp_lan_id lan_id)
{
    if (!dp_netdev_prp_port_enabled(prp_port)) {
        return 0;
    }

    /* Don't add PRP trailer to supervision frames */
    if (dp_netdev_prp_is_supervision_frame(packet)) {
        return 0;
    }

    /* Skip if frame already has PRP trailer */
    if (prp_is_prp_frame(packet)) {
        return 0;
    }

    /* Add PRP trailer */
    uint16_t sequence_nr = prp_get_next_sequence_nr(&prp_port->prp);
    int result = prp_add_trailer(packet, lan_id, sequence_nr);
    
    if (result == 0) {
        prp_port->prp.stats.frames_sent++;
    } else {
        prp_port->prp.stats.errors++;
        VLOG_WARN_RL(&rl, "Failed to add PRP trailer: %s", ovs_strerror(-result));
    }

    return result;
}

void
dp_netdev_prp_generate_supervision(struct dp_netdev_prp_port *prp_port,
                                   const struct eth_addr *src_mac_a,
                                   const struct eth_addr *src_mac_b,
                                   struct dp_packet **packets,
                                   int *n_packets)
{
    *n_packets = 0;

    if (!dp_netdev_prp_port_enabled(prp_port) ||
        !prp_port->prp.config.supervision_enabled) {
        return;
    }

    long long now = time_msec();
    if (!prp_should_send_supervision(&prp_port->prp, now)) {
        return;
    }

    /* Generate supervision frame for this LAN */
    struct dp_packet *supervision = 
        prp_create_supervision_frame(&prp_port->prp, src_mac_a, src_mac_b,
                                     prp_port->lan_id);
    
    if (supervision) {
        packets[(*n_packets)++] = supervision;
        prp_port->prp.stats.supervision_frames_sent++;
        prp_port->prp.last_supervision_time = now;
    }
}

void
dp_netdev_prp_cleanup_tables(struct dp_netdev_prp_port *prp_port,
                             long long now)
{
    if (dp_netdev_prp_port_enabled(prp_port)) {
        prp_cleanup_tables(&prp_port->prp, now);
    }
}

int
dp_netdev_prp_set_config(struct dp_netdev_prp_port *prp_port,
                         const struct prp_port_config *config)
{
    if (!prp_port || !config) {
        return EINVAL;
    }

    prp_port->prp.config = *config;
    prp_port->enabled = config->enabled;
    prp_port->lan_id = config->lan_id;

    return 0;
}

void
dp_netdev_prp_get_stats(struct dp_netdev_prp_port *prp_port,
                        struct prp_port_stats *stats)
{
    if (prp_port && stats) {
        prp_get_stats(&prp_port->prp, stats);
    }
}