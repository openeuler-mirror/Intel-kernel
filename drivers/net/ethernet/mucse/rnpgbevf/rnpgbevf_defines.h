/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright(c) 2022 - 2026 Mucse Corporation. */

#ifndef _RNPGBEVF_DEFINES_H_
#define _RNPGBEVF_DEFINES_H_
#include <linux/skbuff.h>
#include <linux/highmem.h>
/* Device IDs */
#define RNPGBE_DEV_ID_N10_PF0_VF 0x8001
#define RNPGBE_DEV_ID_N10_PF1_VF 0x8002

#define RNPGBE_DEV_ID_N10_PF0_VF_N 0x1010
#define RNPGBE_DEV_ID_N10_PF1_VF_N 0x1011

#define RNPGBE_VF_IRQ_CLEAR_MASK 7
#define RNPGBE_VF_MAX_TX_QUEUES 8
#define RNPGBE_VF_MAX_RX_QUEUES 8

/* DCB define */
#define RNPGBE_VF_MAX_TRAFFIC_CLASS 8

/* Link speed */
typedef u32 rnp_link_speed;
#define RNPGBE_LINK_SPEED_UNKNOWN 0
#define RNPGBE_LINK_SPEED_10_FULL BIT(2)
#define RNPGBE_LINK_SPEED_100_FULL BIT(3)
#define RNPGBE_LINK_SPEED_1GB_FULL BIT(4)
#define RNPGBE_LINK_SPEED_10GB_FULL BIT(5)
#define RNPGBE_LINK_SPEED_40GB_FULL BIT(6)
#define RNPGBE_LINK_SPEED_25GB_FULL BIT(7)
#define RNPGBE_LINK_SPEED_50GB_FULL BIT(8)
#define RNPGBE_LINK_SPEED_100GB_FULL BIT(9)
#define RNPGBE_LINK_SPEED_10_HALF BIT(10)
#define RNPGBE_LINK_SPEED_100_HALF BIT(11)
#define RNPGBE_LINK_SPEED_1GB_HALF BIT(12)
#define RNPGBE_SFP_MODE_10G_LR BIT(13)
#define RNPGBE_SFP_MODE_10G_SR BIT(14)
#define RNPGBE_SFP_MODE_10G_LRM BIT(15)
#define RNPGBE_SFP_MODE_1G_T BIT(16)
#define RNPGBE_SFP_MODE_1G_KX BIT(17)
#define RNPGBE_SFP_MODE_1G_SX BIT(18)
#define RNPGBE_SFP_MODE_1G_LX BIT(19)
#define RNPGBE_SFP_MODE_40G_SR4 BIT(20)
#define RNPGBE_SFP_MODE_40G_CR4 BIT(21)
#define RNPGBE_SFP_MODE_40G_LR4 BIT(22)
#define RNPGBE_SFP_MODE_1G_CX BIT(23)

/* Number of Transmit and Receive Descriptors must be a multiple of 8 */
#define RNPGBE_REQ_TX_DESCRIPTOR_MULTIPLE 8
#define RNPGBE_REQ_RX_DESCRIPTOR_MULTIPLE 8
#define RNPGBE_REQ_TX_BUFFER_GRANULARITY 1024

#define RNP_START_ITR 648 /* ~6000 ints/sec */
#define RNP_4K_ITR 980
#define RNP_20K_ITR 196
#define RNP_LOWEREST_ITR 5

/* Interrupt Vector Allocation Registers */
#define RNPGBE_IVAR_ALLOC_VAL 0x80 /* Interrupt Allocation valid */

#define RNPGBE_VF_INIT_TIMEOUT 200 /* Number of retries to clear RSTI */

/* Transmit Descriptor - Advanced */
struct rnp_tx_desc {
	union {
		__le64 pkt_addr; /* Packet buffer address */
		struct {
			__le32 adr_lo;
			__le32 adr_hi;
		};
	};
	__le16 blen;
	union {
		struct {
			__le16 ip_len : 9;
			__le16 mac_len : 7;
		};
		__le16 mac_ip_len;
	};
	__le16 vlan;
#define RNPGBE_TXD_FLAGS_VLAN_PRIO_MASK 0xe000
#define RNPGBE_TX_FLAGS_VLAN_PRIO_SHIFT 13
#define RNPGBE_TX_FLAGS_VLAN_CFI_SHIFT 12

	__le16 cmd;
#define RNPGBE_TXD_VLAN_VALID BIT(15)
#define RNPGBE_TXD_SVLAN_TYPE BIT(9)
#define RNPGBE_TXD_VLAN_CTRL_NOP (0x00 << 13)
#define RNPGBE_TXD_VLAN_CTRL_RM_VLAN (0x01 << 13)
#define RNPGBE_TXD_VLAN_CTRL_INSERT_VLAN (0x02 << 13)
#define RNPGBE_TXD_L4_CSUM BIT(12)
#define RNPGBE_TXD_IP_CSUM BIT(11)
#define RNPGBE_TXD_TUNNEL_MASK (0x3000000)
#define RNPGBE_TXD_TUNNEL_VXLAN (0x01 << 8)
#define RNPGBE_TXD_TUNNEL_NVGRE (0x02 << 8)
#define RNPGBE_TXD_L4_TYPE_UDP (0x03 << 6)
#define RNPGBE_TXD_L4_TYPE_TCP (0x01 << 6)
#define RNPGBE_TXD_L4_TYPE_SCTP (0x02 << 6)
#define RNPGBE_TXD_FLAG_IPv4 (0 << 5)
#define RNPGBE_TXD_FLAG_IPv6 BIT(5)
#define RNPGBE_TXD_FLAG_TSO BIT(4)
#define RNPGBE_TXD_CMD_RS BIT(2)
#define RNPGBE_TXD_STAT_DD BIT(1)
#define RNPGBE_TXD_CMD_EOP BIT(0)
} __packed;

struct rnp_tx_ctx_desc {
	__le16 mss_len;
	u8 vfnum;
	u8 l4_hdr_len;
	u8 tunnel_hdr_len;
	__le16 inner_vlan;
	u8 vf_veb_flags;
#define VF_IGNORE_VLAN BIT(1) /* bit 57 */
#define VF_VEB_MARK BIT(0) /* bit 56 */
	u32 rev;
	__le16 rev1;
	__le16 cmd;
#define RNPGBE_TXD_FLAG_TO_RPU BIT(15)
#define RNPGBE_TXD_SMAC_CTRL_NOP (0x00 << 12)
#define RNPGBE_TXD_SMAC_CTRL_REPLACE_MACADDR0 (0x02 << 12)
#define RNPGBE_TXD_SMAC_CTRL_REPLACE_MACADDR1 (0x06 << 12)
#define RNPGBE_TXD_CTX_VLAN_CTRL_NOP (0x00 << 10)
#define RNPGBE_TXD_CTX_VLAN_CTRL_RM_VLAN (0x01 << 10)
#define RNPGBE_TXD_CTX_VLAN_CTRL_INSERT_VLAN (0x02 << 10)
#define RNPGBE_TXD_MTI_CRC_PAD_CTRL (0x01000000)
#define RNPGBE_TXD_CTX_CTRL_DESC BIT(3)
#define RNPGBE_TXD_CTX_CMD_RS BIT(2)
#define RNPGBE_TXD_STAT_DD BIT(1)
} __packed;

/* Receive Descriptor - Advanced */
union rnp_rx_desc {
	struct {
		union {
			__le64 pkt_addr;
			/* Packet buffer address */
			struct {
				__le32 addr_lo;
				__le32 addr_hi;
			};
		};
		u8 dummy[6];
		__le16 cmd;
#define RNPGBE_RXD_FLAG_RS BIT(2)
	};

	struct {
		__le32 rss_hash;
		__le16 mark;
		__le16 rev1;
#define RNPGBE_RX_L3_TYPE_MASK BIT(15) /* 1 is ipv4 */
#define VEB_VF_PKG BIT(1) /* bit 49 */
#define VEB_VF_IGNORE_VLAN BIT(0) /* bit 48 */
		__le16 len;
		__le16 padding_len;
		__le16 vlan;
		__le16 cmd;
#define RNPGBE_RXD_STAT_VLAN_VALID BIT(15)
#define RNPGBE_RXD_STAT_STAG (0x01 << 14)
#define RNPGBE_RXD_STAT_TUNNEL_NVGRE (0x02 << 13)
#define RNPGBE_RXD_STAT_TUNNEL_VXLAN (0x01 << 13)
#define RNPGBE_RXD_STAT_ERR_MASK (0x1f << 8)
#define RNPGBE_RXD_STAT_TUNNEL_MASK (0x03 << 13)
#define RNPGBE_RXD_STAT_SCTP_MASK (0x04 << 8)
#define RNPGBE_RXD_STAT_L4_MASK (0x02 << 8)
#define RNPGBE_RXD_STAT_ERR_MASK_NOSCTP (0x1b << 8)
#define RNPGBE_RXD_STAT_L4_SCTP (0x02 << 6)
#define RNPGBE_RXD_STAT_L4_TCP (0x01 << 6)
#define RNPGBE_RXD_STAT_L4_UDP (0x03 << 6)
#define RNPGBE_RXD_STAT_IPV6 BIT(5)
#define RNPGBE_RXD_STAT_IPV4 (0 << 5)
#define RNPGBE_RXD_STAT_PTP BIT(4)
#define RNPGBE_RXD_STAT_DD BIT(1)
#define RNPGBE_RXD_STAT_EOP BIT(0)
	} wb;
} __packed;

/* Interrupt register bitmasks */

#define RNPGBE_EITR_CNT_WDIS 0x80000000
#define RNPGBE_MAX_EITR 0x00000FF8
#define RNPGBE_MIN_EITR 8

/* Error Codes */
#define RNPGBE_ERR_INVALID_MAC_ADDR -1
#define RNPGBE_ERR_RESET_FAILED -2
#define RNPGBE_ERR_INVALID_ARGUMENT -3

static inline void _rnp_skb_dump(const struct sk_buff *skb, bool full_pkt)
{
	static atomic_t can_dump_full = ATOMIC_INIT(5);
	struct net_device *dev = skb->dev;
	struct sk_buff *list_skb;
	int i, len, seg_len;

	if (full_pkt)
		full_pkt = atomic_dec_if_positive(&can_dump_full) >= 0;

	if (full_pkt)
		len = skb->len;
	else
		len = min_t(int, skb->len, MAX_HEADER + 128);

	if (dev)
		pr_debug("dev name=%s feat=0x%pNF\n",
			 dev->name, &dev->features);
	seg_len = min_t(int, skb_headlen(skb), len);
	if (seg_len)
		print_hex_dump_debug("skb linear:   ", DUMP_PREFIX_OFFSET, 16, 1,
				     skb->data, seg_len, false);
	len -= seg_len;

	for (i = 0; len && i < skb_shinfo(skb)->nr_frags; i++) {
		skb_frag_t *frag = &skb_shinfo(skb)->frags[i];
		u32 p_len;
		struct page *p;
		u8 *vaddr;

		p = skb_frag_address(frag);
		p_len = skb_frag_size(frag);
		seg_len = min_t(int, p_len, len);
		vaddr = kmap_atomic(p);
		print_hex_dump_debug("skb frag:     ", DUMP_PREFIX_OFFSET, 16, 1,
				     vaddr, seg_len, false);
		kunmap_atomic(vaddr);
		len -= seg_len;
		if (!len)
			break;
	}

	if (full_pkt && skb_has_frag_list(skb)) {
		pr_debug("skb fraglist:\n");
		skb_walk_frags(skb, list_skb)
			_rnp_skb_dump(list_skb, true);
	}
}

#define TRACE() pr_debug("=[%s] %d ==\n", __func__, __LINE__)

#endif /* _RNPGBEVF_DEFINES_H_ */
