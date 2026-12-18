/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright(c) 2022 - 2026 Mucse Corporation. */

#ifndef _RNPGBE_COMMON_H_
#define _RNPGBE_COMMON_H_

#include <linux/skbuff.h>
#include <linux/highmem.h>
#include "rnpgbe_type.h"
#include "rnpgbe.h"
#include "rnpgbe_regs.h"

struct rnpgbe_adapter;
#define ADAPTER_TO_DEV(adapter) (&(adapter)->pdev->dev)
#define HW_TO_DEV(hw) (&(hw)->pdev->dev)

#define TRACE() pr_debug("==[ %s %d ] ==\n", __func__, __LINE__)

/* ================= registers  read/write helper ===== */
#define p_rnpgbe_wr_reg(reg, val)                                              \
	do {                                                                   \
		pr_debug(" wr-reg: %p <== 0x%08x \t#%-4d %s\n",	               \
		       (reg), (val), __LINE__, __FILE__);                      \
		iowrite32((val), (void *)(reg));                               \
	} while (0)

static inline unsigned int prnpgbe_rd_reg(void *reg)
{
	unsigned int v = ioread32((void *)(reg));

	pr_debug("  %p => 0x%08x\n", reg, v);
	return v;
}

#define rnpgbe_rd_reg(reg) readl(reg)
#define rnpgbe_wr_reg(reg, val) writel((val), reg)

//#define rd32(hw, off) rnpgbe_rd_reg((hw)->hw_addr + (off))
//#define wr32(hw, off, val) rnpgbe_wr_reg((hw)->hw_addr + (off), (val))

#define nic_rd32(nic, off) rnpgbe_rd_reg((nic)->nic_base_addr + (off))
#define nic_wr32(nic, off, val)                                                \
	rnpgbe_wr_reg((nic)->nic_base_addr + (off), (val))

#define dma_ring_rd32(dma, off) rnpgbe_rd_reg((dma)->dma_ring_addr + (off))
#define dma_ring_wr32(dma, off, val)                                           \
	rnpgbe_wr_reg((dma)->dma_ring_addr + (off), (val))
u32 hw_rd32(struct rnpgbe_hw *hw, u32 off);
void hw_wr32(struct rnpgbe_hw *hw, u32 off, u32 val);
u32 dma_rd32(struct rnpgbe_dma_info *dma, u32 off);
void dma_wr32(struct rnpgbe_dma_info *dma, u32 off, u32 val);
u32 eth_rd32(struct rnpgbe_eth_info *eth, u32 off);
void eth_wr32(struct rnpgbe_eth_info *eth, u32 off, u32 val);

#define mac_rd32(mac, off) rnpgbe_rd_reg((mac)->mac_addr + (off))
#define mac_wr32(mac, off, val) rnpgbe_wr_reg((mac)->mac_addr + (off), (val))
#define ring_rd32(ring, off) rnpgbe_rd_reg((ring)->ring_addr + (off))
#define ring_wr32(ring, off, val)                                              \
	rnpgbe_wr_reg((ring)->ring_addr + (off), (val))

#define pwr32(hw, off, val) p_rnpgbe_wr_reg((hw)->hw_addr + (off), (val))

#define rnpgbe_mbx_rd(hw, off) rnpgbe_rd_reg((hw)->ring_msix_base + (off))
#define rnpgbe_mbx_wr(hw, off, val)                                            \
	rnpgbe_wr_reg((hw)->ring_msix_base + (off), val)

#define rnpgbe_set_reg_bit(hw, reg_def, bit)                                   \
	do {                                                                   \
		u32 reg = reg_def;                                             \
		u32 value = rd32(hw, reg);                                     \
		pr_debug("before set  %x %x\n", reg, value);                        \
		value |= BIT((bit));                                        \
		pr_debug("after set %x %x\n", reg, value);                          \
		wr32(hw, reg, value);                                          \
	} while (0)

#define rnpgbe_clr_reg_bit(hw, reg_def, bit)                                   \
	do {                                                                   \
		u32 reg = reg_def;                                             \
		u32 value = rd32(hw, reg);                                     \
		pr_debug("before clr %x %x\n", reg, value);                         \
		value &= (~BIT((bit)));                                    \
		pr_debug("after clr %x %x\n", reg, value);                          \
		wr32(hw, reg, value);                                          \
	} while (0)

#define rnpgbe_vlan_filter_on(hw)                                              \
	rnpgbe_set_reg_bit(hw, RNP_ETH_VLAN_FILTER_ENABLE, 30)
#define rnpgbe_vlan_filter_off(hw)                                             \
	rnpgbe_clr_reg_bit(hw, RNP_ETH_VLAN_FILTER_ENABLE, 30)

static inline __le64 build_ctob(u32 vlan_cmd, u32 mac_ip_len, u32 size)
{
	return cpu_to_le64(((u64)vlan_cmd << 32) | ((u64)mac_ip_len << 16) |
			   ((u64)size));
}

#define MII_BUSY 0x00000001
#define MII_WRITE 0x00000002
#define MII_DATA_MASK GENMASK(15, 0)

extern unsigned int cpu_offset;

extern bool ncsi_need_reset;
int pci_device_check_offline(struct pci_dev *pdev);
#endif /* _RNPGBE_COMMON_H_ */
