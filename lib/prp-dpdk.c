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
#include "prp-dpdk.h"

#ifdef DPDK_NETDEV

#include "dp-packet.h"
#include "dpif-netdev-prp.h"
#include "packets.h"
#include "vlog.h"

VLOG_DEFINE_THIS_MODULE(prp_dpdk);

void
prp_dpdk_process_batch_ingress(struct dp_packet_batch *batch,
                               struct dp_netdev_prp_port *prp_port,
                               long long now)
{
    struct dp_packet *packet;
    struct dp_packet *good_packets[DP_PACKET_BATCH_SIZE];
    int n_good = 0;
    
    if (!dp_netdev_prp_port_enabled(prp_port)) {
        return;
    }
    
    DP_PACKET_BATCH_FOR_EACH (i, packet, batch) {
        enum prp_result result = dp_netdev_prp_process_ingress(prp_port, packet, now);
        
        switch (result) {
        case PRP_RESULT_FORWARD:
            good_packets[n_good++] = packet;
            break;
            
        case PRP_RESULT_DUPLICATE:
            /* Discard duplicate packet */
            dp_packet_delete(packet);
            break;
            
        case PRP_RESULT_PROCESS_SUPERVISION:
            /* Supervision frames are consumed, don't forward */
            dp_packet_delete(packet);
            break;
            
        case PRP_RESULT_ERROR:
            /* Error handling - could log or forward depending on policy */
            good_packets[n_good++] = packet;
            break;
        }
    }
    
    /* Rebuild batch with good packets */
    dp_packet_batch_init(batch);
    for (int i = 0; i < n_good; i++) {
        dp_packet_batch_add(batch, good_packets[i]);
    }
}

void
prp_dpdk_process_batch_egress(struct dp_packet_batch *batch,
                              struct dp_netdev_prp_port *prp_port,
                              enum prp_lan_id lan_id)
{
    struct dp_packet *packet;
    
    if (!dp_netdev_prp_port_enabled(prp_port)) {
        return;
    }
    
    DP_PACKET_BATCH_FOR_EACH (i, packet, batch) {
        dp_netdev_prp_process_egress(prp_port, packet, lan_id);
    }
}

#endif /* DPDK_NETDEV */