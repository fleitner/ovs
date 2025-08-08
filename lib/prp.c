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
#include "prp.h"

#include <string.h>
#include "hash.h"
#include "hmap.h"
#include "ovs-thread.h"
#include "packets.h"
#include "unaligned.h"
#include "util.h"
#include "vlog.h"

VLOG_DEFINE_THIS_MODULE(prp);

/* Hash map node for discard table entries */
struct prp_discard_node {
    struct hmap_node node;
    struct prp_discard_entry entry;
};

/* Hash map node for node table entries */
struct prp_node_table_node {
    struct hmap_node node;
    struct prp_node_entry entry;
};

/* Hash function for discard table entries */
static uint32_t
prp_discard_entry_hash(const struct eth_addr *src_mac, uint16_t sequence_nr)
{
    return hash_bytes(src_mac, sizeof *src_mac, sequence_nr);
}

/* Hash function for node table entries */
static uint32_t
prp_node_entry_hash(const struct eth_addr *mac_a, const struct eth_addr *mac_b)
{
    return hash_bytes(mac_a, sizeof *mac_a, 
                      hash_bytes(mac_b, sizeof *mac_b, 0));
}

void
prp_init(struct prp_context *prp)
{
    hmap_init(&prp->discard_table);
    hmap_init(&prp->node_table);
    memset(&prp->config, 0, sizeof prp->config);
    memset(&prp->stats, 0, sizeof prp->stats);
    prp->next_sequence_nr = 0;
    prp->last_supervision_time = 0;
    ovs_mutex_init(&prp->mutex);
    
    /* Set default configuration */
    prp->config.enabled = false;
    prp->config.lan_id = PRP_LAN_A;
    prp->config.supervision_enabled = true;
    prp->config.supervision_interval_ms = 5000; /* 5 seconds */
    prp->config.discard_table_max_entries = 1024;
    prp->config.discard_entry_timeout_ms = 400; /* 400ms as per IEC 62439-3 */
    prp->config.node_table_max_entries = 256;
    prp->config.node_entry_timeout_ms = 60000; /* 60 seconds */
}

void
prp_destroy(struct prp_context *prp)
{
    struct prp_discard_node *discard_node;
    struct prp_node_table_node *node_table_node;
    
    ovs_mutex_lock(&prp->mutex);
    
    HMAP_FOR_EACH_POP (discard_node, node, &prp->discard_table) {
        free(discard_node);
    }
    hmap_destroy(&prp->discard_table);
    
    HMAP_FOR_EACH_POP (node_table_node, node, &prp->node_table) {
        free(node_table_node);
    }
    hmap_destroy(&prp->node_table);
    
    ovs_mutex_unlock(&prp->mutex);
    ovs_mutex_destroy(&prp->mutex);
}

bool
prp_is_prp_frame(const struct dp_packet *packet)
{
    if (dp_packet_size(packet) < ETH_HEADER_LEN + PRP_TRAILER_SIZE) {
        return false;
    }
    
    const char *tail = (const char *)dp_packet_tail(packet) - PRP_TRAILER_SIZE;
    const struct prp_rct *rct = (const struct prp_rct *)tail;
    
    return ntohs(rct->ethertype) == PRP_ETHERTYPE;
}

bool
prp_extract_rct(const struct dp_packet *packet, struct prp_rct *rct)
{
    if (!prp_is_prp_frame(packet)) {
        return false;
    }
    
    const char *tail = (const char *)dp_packet_tail(packet) - PRP_TRAILER_SIZE;
    memcpy(rct, tail, sizeof *rct);
    return true;
}

int
prp_add_trailer(struct dp_packet *packet, enum prp_lan_id lan_id,
                uint16_t sequence_nr)
{
    if (dp_packet_tailroom(packet) < PRP_TRAILER_SIZE) {
        return -ENOSPC;
    }
    
    struct prp_rct *rct = dp_packet_put_uninit(packet, PRP_TRAILER_SIZE);
    rct->sequence_nr = htons(sequence_nr);
    rct->lan_id = htons(lan_id);
    rct->ethertype = htons(PRP_ETHERTYPE);
    
    return 0;
}

int
prp_remove_trailer(struct dp_packet *packet, struct prp_rct *rct)
{
    if (!prp_extract_rct(packet, rct)) {
        return -EINVAL;
    }
    
    dp_packet_set_size(packet, dp_packet_size(packet) - PRP_TRAILER_SIZE);
    return 0;
}

bool
prp_is_duplicate(struct prp_context *prp, const struct eth_addr *src_mac,
                 uint16_t sequence_nr)
{
    uint32_t hash = prp_discard_entry_hash(src_mac, sequence_nr);
    struct prp_discard_node *node;
    
    ovs_mutex_lock(&prp->mutex);
    HMAP_FOR_EACH_WITH_HASH (node, node, hash, &prp->discard_table) {
        if (eth_addr_equals(node->entry.src_mac, *src_mac) &&
            node->entry.sequence_nr == sequence_nr) {
            ovs_mutex_unlock(&prp->mutex);
            return true;
        }
    }
    ovs_mutex_unlock(&prp->mutex);
    return false;
}

void
prp_update_discard_table(struct prp_context *prp,
                          const struct eth_addr *src_mac,
                          uint16_t sequence_nr, long long now)
{
    uint32_t hash = prp_discard_entry_hash(src_mac, sequence_nr);
    struct prp_discard_node *node;
    
    ovs_mutex_lock(&prp->mutex);
    
    /* Check if entry already exists */
    HMAP_FOR_EACH_WITH_HASH (node, node, hash, &prp->discard_table) {
        if (eth_addr_equals(node->entry.src_mac, *src_mac) &&
            node->entry.sequence_nr == sequence_nr) {
            node->entry.timestamp = now;
            ovs_mutex_unlock(&prp->mutex);
            return;
        }
    }
    
    /* Add new entry if table not full */
    if (hmap_count(&prp->discard_table) < prp->config.discard_table_max_entries) {
        node = xmalloc(sizeof *node);
        node->entry.src_mac = *src_mac;
        node->entry.sequence_nr = sequence_nr;
        node->entry.timestamp = now;
        node->entry.valid = true;
        hmap_insert(&prp->discard_table, &node->node, hash);
    }
    
    ovs_mutex_unlock(&prp->mutex);
}

void
prp_handle_supervision_frame(struct prp_context *prp,
                             const struct dp_packet *packet,
                             long long now)
{
    if (dp_packet_size(packet) < sizeof(struct eth_header) + 
                                   sizeof(struct prp_supervision_tlv) + 
                                   PRP_TRAILER_SIZE) {
        prp->stats.errors++;
        return;
    }
    
    const struct eth_header *eth = dp_packet_eth(packet);
    const struct prp_supervision_tlv *tlv = 
        (const struct prp_supervision_tlv *)((const char *)eth + ETH_HEADER_LEN);
    
    /* Validate supervision frame */
    if (tlv->type != 0x14 || tlv->length != 0x10) {
        prp->stats.errors++;
        return;
    }
    
    /* Update node table */
    uint32_t hash = prp_node_entry_hash(&tlv->mac_address_a, &tlv->mac_address_b);
    struct prp_node_table_node *node;
    
    ovs_mutex_lock(&prp->mutex);
    
    HMAP_FOR_EACH_WITH_HASH (node, node, hash, &prp->node_table) {
        if (eth_addr_equals(node->entry.mac_address_a, tlv->mac_address_a) &&
            eth_addr_equals(node->entry.mac_address_b, tlv->mac_address_b)) {
            node->entry.last_seen = now;
            node->entry.last_sequence_nr = ntohs(tlv->sequence_nr);
            ovs_mutex_unlock(&prp->mutex);
            prp->stats.supervision_frames_received++;
            return;
        }
    }
    
    /* Add new node if table not full */
    if (hmap_count(&prp->node_table) < prp->config.node_table_max_entries) {
        node = xmalloc(sizeof *node);
        node->entry.mac_address_a = tlv->mac_address_a;
        node->entry.mac_address_b = tlv->mac_address_b;
        node->entry.last_seen = now;
        node->entry.last_sequence_nr = ntohs(tlv->sequence_nr);
        node->entry.valid = true;
        hmap_insert(&prp->node_table, &node->node, hash);
    }
    
    ovs_mutex_unlock(&prp->mutex);
    prp->stats.supervision_frames_received++;
}

struct dp_packet *
prp_create_supervision_frame(struct prp_context *prp,
                             const struct eth_addr *src_mac_a,
                             const struct eth_addr *src_mac_b,
                             enum prp_lan_id lan_id)
{
    struct dp_packet *packet = dp_packet_new(PRP_SUPERVISION_FRAME_SIZE);
    
    /* Build Ethernet header */
    struct eth_header *eth = dp_packet_put_zeros(packet, sizeof *eth);
    eth->eth_dst = (struct eth_addr) { { 0x01, 0x15, 0x4e, 0x00, 0x01, 0x00 } };
    eth->eth_src = *src_mac_a;
    eth->eth_type = htons(ETH_TYPE_PRP_SUPERVISION);
    
    /* Build supervision TLV */
    struct prp_supervision_tlv *tlv = dp_packet_put_zeros(packet, sizeof *tlv);
    tlv->type = 0x14;
    tlv->length = 0x10;
    tlv->version = htons(0x0001);
    tlv->sequence_nr = htons(prp_get_next_sequence_nr(prp));
    tlv->prp_suffix = htons(0x88FB);
    tlv->mac_address_a = *src_mac_a;
    tlv->mac_address_b = *src_mac_b;
    
    /* Add PRP trailer */
    if (prp_add_trailer(packet, lan_id, ntohs(tlv->sequence_nr)) != 0) {
        dp_packet_delete(packet);
        return NULL;
    }
    
    /* Pad to minimum frame size */
    while (dp_packet_size(packet) < 64) {
        dp_packet_put_zeros(packet, 1);
    }
    
    return packet;
}

void
prp_cleanup_tables(struct prp_context *prp, long long now)
{
    struct prp_discard_node *discard_node, *next_discard;
    struct prp_node_table_node *node_table_node, *next_node;
    
    ovs_mutex_lock(&prp->mutex);
    
    /* Clean up discard table */
    HMAP_FOR_EACH_SAFE (discard_node, next_discard, node, &prp->discard_table) {
        if (now - discard_node->entry.timestamp > prp->config.discard_entry_timeout_ms) {
            hmap_remove(&prp->discard_table, &discard_node->node);
            free(discard_node);
        }
    }
    
    /* Clean up node table */
    HMAP_FOR_EACH_SAFE (node_table_node, next_node, node, &prp->node_table) {
        if (now - node_table_node->entry.last_seen > prp->config.node_entry_timeout_ms) {
            hmap_remove(&prp->node_table, &node_table_node->node);
            free(node_table_node);
        }
    }
    
    ovs_mutex_unlock(&prp->mutex);
}

void
prp_get_stats(struct prp_context *prp, struct prp_port_stats *stats)
{
    ovs_mutex_lock(&prp->mutex);
    *stats = prp->stats;
    ovs_mutex_unlock(&prp->mutex);
}

void
prp_reset_stats(struct prp_context *prp)
{
    ovs_mutex_lock(&prp->mutex);
    memset(&prp->stats, 0, sizeof prp->stats);
    ovs_mutex_unlock(&prp->mutex);
}