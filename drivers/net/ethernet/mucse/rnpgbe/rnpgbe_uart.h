/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright(c) 2022 - 2026 Mucse Corporation. */

#ifndef __RNPGBE_UART_H__
#define __RNPGBE_UART_H__

#include <linux/module.h>
#include <linux/pci.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/wait.h>
#include <linux/list.h>
#include <linux/bitops.h>
#include <linux/kref.h>
#include <linux/mutex.h>

#include "rnpgbe_type.h"

#define RNPGBE_UART_DRV_NAME		"rnpgbe-uart"
#define RNPGBE_UART_DEV_NAME		"rnpgbe-uart"
#define RNPGBE_UART_MAGIC		0x55415254

#define UART_BAR_OFFSET_N210		0x2b900
#define UART_BAR_OFFSET_N500		0x2b000
#define UART_BAR_SIZE			256

#define UART_BAR_CTRL_STAT		0x00
#define UART_BAR_TX_HEAD		0x04
#define UART_BAR_TX_TAIL		0x08
#define UART_BAR_RX_HEAD		0x0C
#define UART_BAR_RX_TAIL		0x10
#define UART_BAR_BAUD_RATE		0x14
#define UART_BAR_MAGIC			0x18
#define UART_BAR_TX_DATA_BASE		0x20
#define UART_BAR_RX_DATA_BASE		0xA0

#define UART_BAR_DATA_SLOTS		32
#define UART_BAR_DATA_SIZE		128

#define UART_CTRL_EN			BIT(0)
#define UART_CTRL_ACTIVE		BIT(7)

#define RNPGBE_UART_MAX_DEVICES		16

struct rnpgbe_uart_private {
	struct list_head list;
	struct pci_dev *pdev;
	void __iomem *bar_base;
	u32 bar_offset;
	struct rnpgbe_hw *hw;

	/* The VFS can hold cdev references beyond the last file release. */
	struct cdev *cdev;
	dev_t devno;
	struct device *device;
	int device_id;

	u8 tx_data_buf[UART_BAR_DATA_SIZE];
	u8 rx_data_buf[UART_BAR_DATA_SIZE];
	u32 tx_head;
	u32 tx_tail;
	u32 rx_head;
	u32 rx_tail;

	/* Protects RX buffer state and serializes UART BAR data transfers. */
	spinlock_t lock;
	wait_queue_head_t rx_wait;
	wait_queue_head_t tx_wait;

	struct delayed_work poll_work;
	int polling;

	int open_count;
	/* Serializes open_count transitions and the first-open/last-close
	 * hardware handshake against device removal.
	 */
	struct mutex open_lock;
	/* Set once in rnpgbe_uart_exit(); prevents later file operations
	 * from touching BAR memory that is about to be unmapped.
	 */
	bool removed;
	/* Lifetime: one reference held by device_list, one per open file.
	 * rnpgbe_uart_exit() drops the list reference; the last release()
	 * drops the final file reference and frees the memory.
	 */
	struct kref kref;
};

struct rnpgbe_uart_global {
	struct class *class;
	dev_t base_devno;
	DECLARE_BITMAP(allocated_ids, RNPGBE_UART_MAX_DEVICES);
	struct list_head device_list;
	/* Protects device_list and allocated_ids. */
	spinlock_t list_lock;
};

static inline u32 uart_bar_read(struct rnpgbe_uart_private *priv, u32 offset)
{
	return readl(priv->bar_base + priv->bar_offset + offset);
}

static inline void uart_bar_write(struct rnpgbe_uart_private *priv,
				  u32 offset, u32 val)
{
	writel(val, priv->bar_base + priv->bar_offset + offset);
}

static inline u32 byte_to_slot(u32 byte_idx)
{
	return byte_idx >> 2;
}

static inline u32 byte_to_shift(u32 byte_idx)
{
	return (byte_idx & 0x3) << 3;
}

static inline u8 uart_bar_read_tx_byte(struct rnpgbe_uart_private *priv,
				       u32 byte_idx)
{
	u32 slot_offset = byte_to_slot(byte_idx) * 4;
	u32 shift = byte_to_shift(byte_idx);
	u32 val = readl(priv->bar_base + priv->bar_offset +
			UART_BAR_TX_DATA_BASE + slot_offset);

	return (u8)((val >> shift) & 0xFF);
}

static inline void uart_bar_write_tx_byte(struct rnpgbe_uart_private *priv,
					  u32 byte_idx, u8 data)
{
	u32 slot_offset = byte_to_slot(byte_idx) * 4;
	u32 shift = byte_to_shift(byte_idx);
	u32 mask = 0xFFU << shift;
	u32 val = readl(priv->bar_base + priv->bar_offset +
			UART_BAR_TX_DATA_BASE + slot_offset);

	writel((val & ~mask) | ((u32)data << shift),
	       priv->bar_base + priv->bar_offset +
	       UART_BAR_TX_DATA_BASE + slot_offset);
}

static inline u8 uart_bar_read_rx_byte(struct rnpgbe_uart_private *priv,
				       u32 byte_idx)
{
	u32 slot_offset = byte_to_slot(byte_idx) * 4;
	u32 shift = byte_to_shift(byte_idx);
	u32 val = readl(priv->bar_base + priv->bar_offset +
			UART_BAR_RX_DATA_BASE + slot_offset);

	return (u8)((val >> shift) & 0xFF);
}

static inline void uart_bar_write_rx_byte(struct rnpgbe_uart_private *priv,
					  u32 byte_idx, u8 data)
{
	u32 slot_offset = byte_to_slot(byte_idx) * 4;
	u32 shift = byte_to_shift(byte_idx);
	u32 mask = 0xFFU << shift;
	u32 val = readl(priv->bar_base + priv->bar_offset +
			UART_BAR_RX_DATA_BASE + slot_offset);

	writel((val & ~mask) | ((u32)data << shift),
	       priv->bar_base + priv->bar_offset +
	       UART_BAR_RX_DATA_BASE + slot_offset);
}

static inline int uart_bar_valid(struct rnpgbe_uart_private *priv)
{
	return (uart_bar_read(priv, UART_BAR_MAGIC) == RNPGBE_UART_MAGIC);
}

int rnpgbe_uart_init(struct pci_dev *pdev, void __iomem *bar_base,
		     struct rnpgbe_hw *hw);
void rnpgbe_uart_exit(struct pci_dev *pdev, struct rnpgbe_hw *hw);
int rnpgbe_uart_global_init(void);
void rnpgbe_uart_global_exit(void);
int rnpgbe_uart_is_open(struct pci_dev *pdev);

#endif
