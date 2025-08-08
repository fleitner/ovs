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

#ifndef DPIF_NETDEV_PRP_H
#define DPIF_NETDEV_PRP_H 1

#include "dp-packet.h"
#include "dpif-netdev-private.h"
#include "prp.h"

#ifdef  __cplusplus
extern "C" {
#endif

/* PRP-enabled port configuration and context */
struct dp_netdev_prp_port {
    struct prp_context prp;        /* PRP protocol context */
    bool enabled;                  /* Whether PRP is enabled on this port */
    odp_port_t partner_port;       /* Partner port for redundancy */
    enum prp_lan_id lan_id;        /* LAN A or LAN B identifier */
};

/* PRP packet processing results */
enum prp_result {
    PRP_RESULT_FORWARD,            /* Forward packet normally */
    PRP_RESULT_DUPLICATE,          /* Duplicate packet, should be discarded */
    PRP_RESULT_PROCESS_SUPERVISION,/* Process as supervision frame */
    PRP_RESULT_ERROR,              /* Processing error */
};

/* Function declarations */
void dp_netdev_prp_port_init(struct dp_netdev_prp_port *prp_port);
void dp_netdev_prp_port_destroy(struct dp_netdev_prp_port *prp_port);

enum prp_result dp_netdev_prp_process_ingress(struct dp_netdev_prp_port *prp_port,
                                               struct dp_packet *packet,
                                               long long now);

int dp_netdev_prp_process_egress(struct dp_netdev_prp_port *prp_port,
                                 struct dp_packet *packet,
                                 enum prp_lan_id lan_id);

void dp_netdev_prp_generate_supervision(struct dp_netdev_prp_port *prp_port,
                                        const struct eth_addr *src_mac_a,
                                        const struct eth_addr *src_mac_b,
                                        struct dp_packet **packets,
                                        int *n_packets);

void dp_netdev_prp_cleanup_tables(struct dp_netdev_prp_port *prp_port,
                                  long long now);

int dp_netdev_prp_set_config(struct dp_netdev_prp_port *prp_port,
                             const struct prp_port_config *config);

void dp_netdev_prp_get_stats(struct dp_netdev_prp_port *prp_port,
                             struct prp_port_stats *stats);

/* Inline helper functions */
static inline bool
dp_netdev_prp_port_enabled(const struct dp_netdev_prp_port *prp_port)
{
    return prp_port && prp_port->enabled;
}

static inline bool
dp_netdev_prp_is_supervision_frame(const struct dp_packet *packet)
{
    const struct eth_header *eth = dp_packet_eth(packet);
    if (!eth) {
        return false;
    }
    
    /* Check for PRP supervision multicast address */
    static const struct eth_addr prp_supervision_addr = 
        { { 0x01, 0x15, 0x4e, 0x00, 0x01, 0x00 } };
    
    return eth_addr_equals(eth->eth_dst, prp_supervision_addr);
}

#ifdef  __cplusplus
}
#endif

#endif /* dpif-netdev-prp.h */