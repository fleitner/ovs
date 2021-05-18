/*
 * Copyright (c) 2021 Red Hat, Inc.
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
#include <stdlib.h>
#include <string.h>

#include "coverage.h"
#include "dp-packet.h"
#include "dp-packet-gso.h"
#include "netdev-provider.h"

COVERAGE_DEFINE(soft_seg_good);

/* Retuns a new packet that is a segment of packet 'p'.
 *
 * The new packet is initialized with 'hdr_len' bytes from the
 * start of packet 'p' and then appended with 'data_len' bytes
 * from the 'data' buffer.
 *
 * Note: The packet headers are not updated. */
static struct dp_packet *
dp_packet_gso_seg_new(const struct dp_packet *p, size_t hdr_len,
                      const char *data, size_t data_len)
{
    struct dp_packet *seg = dp_packet_new_with_headroom(hdr_len + data_len,
                                                        dp_packet_headroom(p));

    /* Append the original packet headers and then the payload. */
    dp_packet_put(seg, dp_packet_data(p), hdr_len);
    dp_packet_put(seg, data, data_len);

    /* The new segment should have the same offsets. */
    seg->l2_5_ofs = p->l2_5_ofs;
    seg->l3_ofs = p->l3_ofs;
    seg->l4_ofs = p->l4_ofs;

    /* The protocol headers remain the same, so preserve hash and mark. */
    *dp_packet_rss_ptr(seg) = dp_packet_get_rss_hash(p);
    *dp_packet_flow_mark_ptr(seg) = *dp_packet_flow_mark_ptr(p);

    /* The segment should inherit all the offloading flags from the
     * original packet, except for the TCP segmentation flag. */
    *dp_packet_ol_flags_ptr(seg) =  *dp_packet_ol_flags_ptr(p);
    dp_packet_ol_reset_tcp_seg(seg);

    return seg;
}

/* Returns the calculated number of TCP segments in packet 'p'. */
int
dp_packet_gso_nr_segs(struct dp_packet *p)
{
    uint16_t segsz = dp_packet_get_tso_segsz(p);
    const char *data_tail;
    const char *data_pos;
    int n_segs;

    data_pos = dp_packet_get_tcp_payload(p);
    data_tail = (char *) dp_packet_tail(p) - dp_packet_l2_pad_size(p);
    data_pos = dp_packet_get_tcp_payload(p);
    n_segs = DIV_ROUND_UP((data_tail - data_pos), segsz);

    return n_segs;

}

/* Perform software segmentation on packet 'p'.
 * On success, returns 0, and all the segments are added to the array
 * of preallocated batches in 'batches' starting at batch at position
 * 'batch_pos'.
 * On error, returns positive errno. */
int
dp_packet_gso(struct dp_packet *p, struct dp_packet_batch **batches,
              size_t *batch_pos)
{
    struct tcp_header *tcp_hdr;
    struct ip_header *ip_hdr;
    struct dp_packet *seg;
    uint32_t tcp_seq;
    uint16_t ip_id;
    int n_batches;
    int hdr_len;

    tcp_hdr = dp_packet_l4(p);
    tcp_seq = ntohl(get_16aligned_be32(&tcp_hdr->tcp_seq));
    hdr_len = ((char *)dp_packet_l4(p) - (char *)dp_packet_eth(p))
              + TCP_OFFSET(tcp_hdr->tcp_ctl) * 4;
    ip_id = 0;
    if (dp_packet_ol_tx_ipv4(p)) {
        ip_hdr = dp_packet_l3(p);
        ip_id = ntohs(ip_hdr->ip_id);
    }

    uint16_t tso_segsz = dp_packet_get_tso_segsz(p);
    const char *data_tail = (char *) dp_packet_tail(p)
                            - dp_packet_l2_pad_size(p);
    const char *data_pos = dp_packet_get_tcp_payload(p);
    int n_segs = dp_packet_gso_nr_segs(p);
    int b_cnt = 0;
    int seg_len;
    for (int i = 0; i < n_segs; i++) {
        seg_len = data_tail - data_pos;
        if (seg_len > tso_segsz) {
            seg_len = tso_segsz;
        }

        seg = dp_packet_gso_seg_new(p, hdr_len, data_pos, seg_len);
        data_pos += seg_len;

        /* Update L3 header. */
        if (dp_packet_ol_tx_ipv4(seg)) {
            ip_hdr = dp_packet_l3(seg);
            ip_hdr->ip_tot_len = htons(seg_len);
            ip_hdr->ip_id = htons(ip_id);
            ip_hdr->ip_csum = 0;
            ip_id++;
        } else {
            struct ovs_16aligned_ip6_hdr *ip6_hdr = dp_packet_l3(seg);

            ip6_hdr->ip6_ctlun.ip6_un1.ip6_un1_plen = htons(seg_len);
        }

        /* Update L4 header. */
        tcp_hdr = dp_packet_l4(seg);
        put_16aligned_be32(&tcp_hdr->tcp_seq, htonl(tcp_seq));
        tcp_seq += dp_packet_l4_size(seg) + TCP_OFFSET(tcp_hdr->tcp_ctl) * 4;
        if (OVS_LIKELY(i < (n_segs - 1))) {
            /* Reset flags PUSH and FIN unless it is the last segment. */
            uint16_t tcp_flags = TCP_FLAGS(tcp_hdr->tcp_ctl)
                                 & ~(TCP_PSH|TCP_FIN);
            tcp_hdr->tcp_ctl = TCP_CTL(tcp_flags, 5);
        }

        if (dp_packet_batch_is_full(batches[*batch_pos])) {
            *batch_pos += 1;
        }

        dp_packet_batch_add(batches[*batch_pos], seg);
    }

    COVERAGE_INC(soft_seg_good);
    return n_batches;
}
