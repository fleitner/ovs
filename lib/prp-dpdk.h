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

#ifndef PRP_DPDK_H
#define PRP_DPDK_H 1

#include "prp.h"

#ifdef DPDK_NETDEV
#include <rte_mbuf.h>
#include <rte_ether.h>
#include <rte_byteorder.h>
#endif

#ifdef  __cplusplus
extern "C" {
#endif

#ifdef DPDK_NETDEV

/* DPDK-optimized PRP processing functions */
static inline bool
prp_dpdk_is_prp_frame(const struct rte_mbuf *mbuf)
{
    if (rte_pktmbuf_pkt_len(mbuf) < sizeof(struct rte_ether_hdr) + PRP_TRAILER_SIZE) {
        return false;
    }
    
    const char *tail = rte_pktmbuf_mtod_offset(mbuf, const char *, 
                                              rte_pktmbuf_pkt_len(mbuf) - PRP_TRAILER_SIZE);
    const struct prp_rct *rct = (const struct prp_rct *)tail;
    
    return rte_be_to_cpu_16(rct->ethertype) == PRP_ETHERTYPE;
}

static inline int
prp_dpdk_add_trailer_fast(struct rte_mbuf *mbuf, enum prp_lan_id lan_id,
                          uint16_t sequence_nr)
{
    if (rte_pktmbuf_tailroom(mbuf) < PRP_TRAILER_SIZE) {
        return -ENOSPC;
    }
    
    struct prp_rct *rct = (struct prp_rct *)rte_pktmbuf_append(mbuf, PRP_TRAILER_SIZE);
    if (!rct) {
        return -ENOSPC;
    }
    
    rct->sequence_nr = rte_cpu_to_be_16(sequence_nr);
    rct->lan_id = rte_cpu_to_be_16(lan_id);
    rct->ethertype = rte_cpu_to_be_16(PRP_ETHERTYPE);
    
    return 0;
}

static inline int
prp_dpdk_remove_trailer_fast(struct rte_mbuf *mbuf, struct prp_rct *rct_out)
{
    if (!prp_dpdk_is_prp_frame(mbuf)) {
        return -EINVAL;
    }
    
    const char *tail = rte_pktmbuf_mtod_offset(mbuf, const char *, 
                                              rte_pktmbuf_pkt_len(mbuf) - PRP_TRAILER_SIZE);
    if (rct_out) {
        rte_memcpy(rct_out, tail, sizeof(*rct_out));
    }
    
    return rte_pktmbuf_trim(mbuf, PRP_TRAILER_SIZE);
}

/* Batch processing functions for DPDK */
void prp_dpdk_process_batch_ingress(struct dp_packet_batch *batch,
                                    struct dp_netdev_prp_port *prp_port,
                                    long long now);

void prp_dpdk_process_batch_egress(struct dp_packet_batch *batch,
                                   struct dp_netdev_prp_port *prp_port,
                                   enum prp_lan_id lan_id);

#else

/* Non-DPDK fallback functions */
#define prp_dpdk_process_batch_ingress(batch, prp_port, now) \
    do { \
        struct dp_packet *packet; \
        DP_PACKET_BATCH_FOR_EACH (i, packet, batch) { \
            dp_netdev_prp_process_ingress(prp_port, packet, now); \
        } \
    } while (0)

#define prp_dpdk_process_batch_egress(batch, prp_port, lan_id) \
    do { \
        struct dp_packet *packet; \
        DP_PACKET_BATCH_FOR_EACH (i, packet, batch) { \
            dp_netdev_prp_process_egress(prp_port, packet, lan_id); \
        } \
    } while (0)

#endif /* DPDK_NETDEV */

#ifdef  __cplusplus
}
#endif

#endif /* prp-dpdk.h */