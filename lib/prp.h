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

#ifndef PRP_H
#define PRP_H 1

#include <stdint.h>
#include <stdbool.h>
#include "dp-packet.h"
#include "flow.h"
#include "packets.h"

#ifdef  __cplusplus
extern "C" {
#endif

#define PRP_ETHERTYPE 0x88FB
#define PRP_TRAILER_SIZE 6
#define PRP_MAX_SEQUENCE_NUM 0xFFFF
#define PRP_SUPERVISION_FRAME_SIZE 64
#define PRP_MAX_NODE_TABLE_SIZE 256

/* PRP LAN Identifier values */
enum prp_lan_id {
    PRP_LAN_A = 0x1080,
    PRP_LAN_B = 0x1081,
};

/* PRP RCT (Redundancy Control Trailer) structure */
struct prp_rct {
    ovs_be16 sequence_nr;
    ovs_be16 lan_id;
    ovs_be16 ethertype;
} __attribute__((packed));

BUILD_ASSERT_DECL(sizeof(struct prp_rct) == PRP_TRAILER_SIZE);

/* PRP Supervision Frame TLV structure */
struct prp_supervision_tlv {
    uint8_t type;
    uint8_t length;
    ovs_be16 version;
    ovs_be16 sequence_nr;
    ovs_be16 prp_suffix;
    struct eth_addr mac_address_a;
    struct eth_addr mac_address_b;
    uint8_t reserved[12];
} __attribute__((packed));

/* PRP duplicate discard table entry */
struct prp_discard_entry {
    struct eth_addr src_mac;
    uint16_t sequence_nr;
    long long timestamp;
    bool valid;
};

/* PRP node table for supervision frames */
struct prp_node_entry {
    struct eth_addr mac_address_a;
    struct eth_addr mac_address_b;
    long long last_seen;
    uint16_t last_sequence_nr;
    bool valid;
};

/* PRP configuration per port */
struct prp_port_config {
    bool enabled;
    enum prp_lan_id lan_id;
    bool supervision_enabled;
    uint32_t supervision_interval_ms;
    uint32_t discard_table_max_entries;
    uint32_t discard_entry_timeout_ms;
    uint32_t node_table_max_entries;
    uint32_t node_entry_timeout_ms;
};

/* PRP statistics per port */
struct prp_port_stats {
    uint64_t frames_sent;
    uint64_t frames_received;
    uint64_t duplicates_discarded;
    uint64_t supervision_frames_sent;
    uint64_t supervision_frames_received;
    uint64_t prp_frames_processed;
    uint64_t errors;
};

/* Main PRP context structure */
struct prp_context {
    struct hmap discard_table;          /* Hash map of prp_discard_entry */
    struct hmap node_table;             /* Hash map of prp_node_entry */
    struct prp_port_config config;
    struct prp_port_stats stats;
    
    uint16_t next_sequence_nr;          /* Next sequence number to use */
    long long last_supervision_time;   /* Last supervision frame time */
    
    struct ovs_mutex mutex;             /* Protects tables and counters */
};

/* Function declarations */
void prp_init(struct prp_context *prp);
void prp_destroy(struct prp_context *prp);

bool prp_is_prp_frame(const struct dp_packet *packet);
bool prp_extract_rct(const struct dp_packet *packet, struct prp_rct *rct);

int prp_add_trailer(struct dp_packet *packet, enum prp_lan_id lan_id,
                    uint16_t sequence_nr);
int prp_remove_trailer(struct dp_packet *packet, struct prp_rct *rct);

bool prp_is_duplicate(struct prp_context *prp, const struct eth_addr *src_mac,
                      uint16_t sequence_nr);
void prp_update_discard_table(struct prp_context *prp,
                              const struct eth_addr *src_mac,
                              uint16_t sequence_nr, long long now);

void prp_handle_supervision_frame(struct prp_context *prp,
                                  const struct dp_packet *packet,
                                  long long now);
struct dp_packet *prp_create_supervision_frame(struct prp_context *prp,
                                                const struct eth_addr *src_mac_a,
                                                const struct eth_addr *src_mac_b,
                                                enum prp_lan_id lan_id);

void prp_cleanup_tables(struct prp_context *prp, long long now);
void prp_get_stats(struct prp_context *prp, struct prp_port_stats *stats);
void prp_reset_stats(struct prp_context *prp);

/* Inline helper functions */
static inline uint16_t
prp_get_next_sequence_nr(struct prp_context *prp)
{
    ovs_mutex_lock(&prp->mutex);
    uint16_t seq = prp->next_sequence_nr++;
    if (prp->next_sequence_nr > PRP_MAX_SEQUENCE_NUM) {
        prp->next_sequence_nr = 0;
    }
    ovs_mutex_unlock(&prp->mutex);
    return seq;
}

static inline bool
prp_should_send_supervision(struct prp_context *prp, long long now)
{
    return prp->config.supervision_enabled &&
           (now - prp->last_supervision_time) >= 
           prp->config.supervision_interval_ms;
}

#ifdef  __cplusplus
}
#endif

#endif /* prp.h */