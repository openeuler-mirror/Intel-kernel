// SPDX-License-Identifier: GPL-2.0
/* Copyright(c) 2022 - 2026 Mucse Corporation. */

#include <linux/bitmap.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/wait.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/poll.h>
#include <linux/delay.h>
#include <linux/tty.h>
#include <linux/termios.h>

#include "rnpgbe.h"
#include "rnpgbe_uart.h"

static struct rnpgbe_uart_global rnpgbe_uart_global;

static void rnpgbe_uart_free_id(int id)
{
	unsigned long flags;

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	__clear_bit(id, rnpgbe_uart_global.allocated_ids);
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);
}

static struct rnpgbe_uart_private *rnpgbe_uart_find_and_get(const struct cdev *cdev)
{
	struct rnpgbe_uart_private *priv;
	unsigned long flags;

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	list_for_each_entry(priv, &rnpgbe_uart_global.device_list, list) {
		if (priv->cdev == cdev) {
			kref_get(&priv->kref);
			spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);
			return priv;
		}
	}
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);
	return NULL;
}

static void rnpgbe_uart_priv_free(struct kref *kref)
{
	struct rnpgbe_uart_private *priv =
		container_of(kref, struct rnpgbe_uart_private, kref);

	kfree(priv);
}

static void rnpgbe_uart_poll_work(struct work_struct *work)
{
	struct rnpgbe_uart_private *priv =
		container_of(work, struct rnpgbe_uart_private, poll_work.work);
	u32 fw_tx_head, fw_tx_tail;
	int has_new_data = 0;
	unsigned long flags;
	u8 data;

	if (!READ_ONCE(priv->polling))
		return;

	spin_lock_irqsave(&priv->lock, flags);
	if (READ_ONCE(priv->removed) || !READ_ONCE(priv->polling)) {
		spin_unlock_irqrestore(&priv->lock, flags);
		return;
	}
	if (!uart_bar_valid(priv)) {
		spin_unlock_irqrestore(&priv->lock, flags);
		goto reschedule;
	}

	fw_tx_head = uart_bar_read(priv, UART_BAR_TX_HEAD);
	fw_tx_tail = uart_bar_read(priv, UART_BAR_TX_TAIL);
	if (fw_tx_head >= UART_BAR_DATA_SIZE ||
	    fw_tx_tail >= UART_BAR_DATA_SIZE ||
	    priv->rx_head >= UART_BAR_DATA_SIZE ||
	    priv->rx_tail >= UART_BAR_DATA_SIZE) {
		spin_unlock_irqrestore(&priv->lock, flags);
		goto reschedule;
	}

	while (fw_tx_tail != fw_tx_head) {
		data = uart_bar_read_tx_byte(priv, fw_tx_tail);

		if (((priv->rx_head + 1) % UART_BAR_DATA_SIZE) == priv->rx_tail)
			break;

		priv->rx_data_buf[priv->rx_head] = data;
		priv->rx_head = (priv->rx_head + 1) % UART_BAR_DATA_SIZE;
		has_new_data = 1;

		fw_tx_tail = (fw_tx_tail + 1) % UART_BAR_DATA_SIZE;
	}

	uart_bar_write(priv, UART_BAR_TX_TAIL, fw_tx_tail);

	spin_unlock_irqrestore(&priv->lock, flags);

	if (has_new_data)
		wake_up_interruptible(&priv->rx_wait);

reschedule:
	if (READ_ONCE(priv->polling))
		schedule_delayed_work(&priv->poll_work, msecs_to_jiffies(1));
}

static int rnpgbe_uart_open(struct inode *inode, struct file *filp)
{
	struct rnpgbe_uart_private *priv = rnpgbe_uart_find_and_get(inode->i_cdev);
	struct rnpgbe_hw *hw;

	if (!priv)
		return -ENODEV;

	mutex_lock(&priv->open_lock);
	if (priv->removed) {
		mutex_unlock(&priv->open_lock);
		kref_put(&priv->kref, rnpgbe_uart_priv_free);
		return -ENODEV;
	}

	hw = priv->hw;
	filp->private_data = priv;

	if (priv->open_count++ == 0) {
		WRITE_ONCE(priv->polling, 1);

		priv->tx_head = uart_bar_read(priv, UART_BAR_TX_HEAD);
		priv->tx_tail = uart_bar_read(priv, UART_BAR_TX_TAIL);
		priv->rx_head = uart_bar_read(priv, UART_BAR_RX_HEAD);
		priv->rx_tail = uart_bar_read(priv, UART_BAR_RX_TAIL);

		if (hw->ops.driver_status)
			hw->ops.driver_status(hw, true,
					      rnpgbe_driver_virtuart);
		uart_bar_write(priv, UART_BAR_CTRL_STAT,
			       UART_CTRL_EN | UART_CTRL_ACTIVE);
		schedule_delayed_work(&priv->poll_work, 0);
	}
	mutex_unlock(&priv->open_lock);

	return 0;
}

static int rnpgbe_uart_release(struct inode *inode, struct file *filp)
{
	struct rnpgbe_uart_private *priv = filp->private_data;
	struct rnpgbe_hw *hw;

	if (!priv)
		return 0;

	mutex_lock(&priv->open_lock);
	hw = priv->hw;
	if (--priv->open_count == 0 && !priv->removed) {
		WRITE_ONCE(priv->polling, 0);
		cancel_delayed_work_sync(&priv->poll_work);
		if (hw->ops.driver_status)
			hw->ops.driver_status(hw, false,
					      rnpgbe_driver_virtuart);
		uart_bar_write(priv, UART_BAR_CTRL_STAT, 0);
	}
	mutex_unlock(&priv->open_lock);

	kref_put(&priv->kref, rnpgbe_uart_priv_free);
	return 0;
}

static ssize_t rnpgbe_uart_read(struct file *filp, char __user *buf, size_t count, loff_t *off)
{
	struct rnpgbe_uart_private *priv = filp->private_data;
	unsigned long flags;
	ssize_t bytes_read = 0;
	int ret;
	u8 data;

	if (!priv)
		return -ENODEV;

	if (READ_ONCE(priv->removed))
		return -ENODEV;

	if (count == 0)
		return 0;

	for (;;) {
		spin_lock_irqsave(&priv->lock, flags);
		if (READ_ONCE(priv->removed)) {
			spin_unlock_irqrestore(&priv->lock, flags);
			return -ENODEV;
		}
		if (priv->rx_head >= UART_BAR_DATA_SIZE ||
		    priv->rx_tail >= UART_BAR_DATA_SIZE) {
			spin_unlock_irqrestore(&priv->lock, flags);
			return -EIO;
		}
		if (priv->rx_head != priv->rx_tail)
			break;

		spin_unlock_irqrestore(&priv->lock, flags);
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		ret = wait_event_interruptible(priv->rx_wait,
				READ_ONCE(priv->rx_head) != READ_ONCE(priv->rx_tail) ||
				READ_ONCE(priv->removed));
		if (ret)
			return ret;
	}

	while (priv->rx_head != priv->rx_tail && bytes_read < count) {
		data = priv->rx_data_buf[priv->rx_tail];
		priv->rx_tail = (priv->rx_tail + 1) % UART_BAR_DATA_SIZE;

		spin_unlock_irqrestore(&priv->lock, flags);

		if (copy_to_user(buf + bytes_read, &data, 1))
			return -EFAULT;

		bytes_read++;

		spin_lock_irqsave(&priv->lock, flags);
	}

	spin_unlock_irqrestore(&priv->lock, flags);

	return bytes_read;
}

static ssize_t rnpgbe_uart_write(struct file *filp, const char __user *buf,
				 size_t count, loff_t *off)
{
	struct rnpgbe_uart_private *priv = filp->private_data;
	ssize_t bytes_written = 0;
	u32 fw_rx_tail, fw_rx_head;
	unsigned long flags;
	int timeout = 0;
	u8 data;

	if (!priv)
		return -ENODEV;

	if (READ_ONCE(priv->removed))
		return -ENODEV;

	while (bytes_written < count && timeout < 100) {
		if (copy_from_user(&data, buf + bytes_written, 1))
			return -EFAULT;

		/* Convert LF to CR for NT-Shell compatibility */
		if (data == '\n')
			data = '\r';

		spin_lock_irqsave(&priv->lock, flags);
		if (READ_ONCE(priv->removed)) {
			spin_unlock_irqrestore(&priv->lock, flags);
			return bytes_written ? bytes_written : -ENODEV;
		}
		if (!uart_bar_valid(priv)) {
			spin_unlock_irqrestore(&priv->lock, flags);
			return bytes_written ? bytes_written : -EIO;
		}

		fw_rx_head = uart_bar_read(priv, UART_BAR_RX_HEAD);
		fw_rx_tail = uart_bar_read(priv, UART_BAR_RX_TAIL);
		if (fw_rx_head >= UART_BAR_DATA_SIZE ||
		    fw_rx_tail >= UART_BAR_DATA_SIZE) {
			spin_unlock_irqrestore(&priv->lock, flags);
			return bytes_written ? bytes_written : -EIO;
		}

		if (((fw_rx_head + 1) % UART_BAR_DATA_SIZE) == fw_rx_tail) {
			spin_unlock_irqrestore(&priv->lock, flags);
			if (filp->f_flags & O_NONBLOCK) {
				if (bytes_written == 0)
					return -EAGAIN;
				break;
			}
			usleep_range(1000, 2000);
			timeout++;
			continue;
		}

		uart_bar_write_rx_byte(priv, fw_rx_head, data);
		fw_rx_head = (fw_rx_head + 1) % UART_BAR_DATA_SIZE;
		uart_bar_write(priv, UART_BAR_RX_HEAD, fw_rx_head);

		spin_unlock_irqrestore(&priv->lock, flags);

		bytes_written++;
		timeout = 0;
	}

	return bytes_written;
}

static unsigned int rnpgbe_uart_poll(struct file *filp, poll_table *wait)
{
	struct rnpgbe_uart_private *priv = filp->private_data;
	unsigned int mask = 0;

	if (!priv)
		return POLLERR;

	if (READ_ONCE(priv->removed))
		return POLLHUP;

	poll_wait(filp, &priv->rx_wait, wait);

	if (priv->rx_head != priv->rx_tail)
		mask |= POLLIN | POLLRDNORM;

	mask |= POLLOUT | POLLWRNORM;

	return mask;
}

static ssize_t bdf_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct rnpgbe_uart_private *priv = dev_get_drvdata(dev);

	if (!priv || !priv->pdev)
		return 0;

	return sprintf(buf, "%s\n", pci_name(priv->pdev));
}

static DEVICE_ATTR_RO(bdf);

static long rnpgbe_uart_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct rnpgbe_uart_private *priv = filp->private_data;

	if (!priv)
		return -ENODEV;

	switch (cmd) {
	case TCGETS: {
		struct termios kterm = {
			.c_iflag = ICRNL,
			.c_oflag = OPOST | ONLCR,
			.c_cflag = B115200 | CS8 | CREAD | CLOCAL,
			.c_lflag = ISIG | ICANON | ECHO | ECHOE,
			.c_cc = { 0 }
		};
		if (copy_to_user((void __user *)arg, &kterm, sizeof(kterm)))
			return -EFAULT;
		return 0;
	}
	case TCSETS:
	case TCSETSW:
	case TCSETSF:
		return 0;
	case TIOCMGET:
		return put_user(TIOCM_DTR | TIOCM_RTS, (unsigned int __user *)arg);
	case TIOCMSET:
		return 0;
	default:
		return -ENOIOCTLCMD;
	}
}

static const struct file_operations rnpgbe_uart_fops = {
	.owner      = THIS_MODULE,
	.open       = rnpgbe_uart_open,
	.release    = rnpgbe_uart_release,
	.read       = rnpgbe_uart_read,
	.write      = rnpgbe_uart_write,
	.poll       = rnpgbe_uart_poll,
	.unlocked_ioctl = rnpgbe_uart_ioctl,
};

int rnpgbe_uart_global_init(void)
{
	struct class *uart_class;
	int ret;

	INIT_LIST_HEAD(&rnpgbe_uart_global.device_list);
	spin_lock_init(&rnpgbe_uart_global.list_lock);

	ret = alloc_chrdev_region(&rnpgbe_uart_global.base_devno, 0,
				  RNPGBE_UART_MAX_DEVICES,
				  RNPGBE_UART_DEV_NAME);
	if (ret)
		return ret;

	uart_class = rnpgbe_class_create(RNPGBE_UART_DEV_NAME);
	if (IS_ERR(uart_class)) {
		unregister_chrdev_region(rnpgbe_uart_global.base_devno,
					 RNPGBE_UART_MAX_DEVICES);
		return PTR_ERR(uart_class);
	}

	rnpgbe_uart_global.class = uart_class;
	return 0;
}

void rnpgbe_uart_global_exit(void)
{
	if (!rnpgbe_uart_global.class)
		return;

	class_destroy(rnpgbe_uart_global.class);
	rnpgbe_uart_global.class = NULL;
	unregister_chrdev_region(rnpgbe_uart_global.base_devno, RNPGBE_UART_MAX_DEVICES);
}

int rnpgbe_uart_init(struct pci_dev *pdev, void __iomem *bar_base, struct rnpgbe_hw *hw)
{
	struct rnpgbe_uart_private *priv;
	unsigned long flags;
	u32 bar_offset;
	int ret;
	int id;
	//u32 magic;

	if (PCI_FUNC(pdev->devfn) != 0)
		return 0;

	if (hw->hw_type == rnpgbe_hw_n500)
		bar_offset = UART_BAR_OFFSET_N500;
	else
		bar_offset = UART_BAR_OFFSET_N210;

	//magic = readl(bar_base + bar_offset + UART_BAR_MAGIC);
	//if (magic != RNPGBE_UART_MAGIC) {
	if (!hw->virt_uart || !rnpgbe_uart_global.class)
		return 0;

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->pdev = pdev;
	priv->bar_base = bar_base;
	priv->bar_offset = bar_offset;
	priv->hw = hw;

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	id = find_first_zero_bit(rnpgbe_uart_global.allocated_ids,
				 RNPGBE_UART_MAX_DEVICES);
	if (id < RNPGBE_UART_MAX_DEVICES)
		__set_bit(id, rnpgbe_uart_global.allocated_ids);
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);

	if (id == RNPGBE_UART_MAX_DEVICES) {
		kfree(priv);
		dev_warn(&pdev->dev, "No UART device IDs available\n");
		return -ENOSPC;
	}

	priv->device_id = id;
	priv->devno = MKDEV(MAJOR(rnpgbe_uart_global.base_devno), id);

	spin_lock_init(&priv->lock);
	init_waitqueue_head(&priv->rx_wait);
	init_waitqueue_head(&priv->tx_wait);
	INIT_DELAYED_WORK(&priv->poll_work, rnpgbe_uart_poll_work);
	mutex_init(&priv->open_lock);
	priv->removed = false;
	kref_init(&priv->kref);

	priv->cdev = cdev_alloc();
	if (!priv->cdev) {
		rnpgbe_uart_free_id(id);
		kfree(priv);
		return -ENOMEM;
	}
	priv->cdev->ops = &rnpgbe_uart_fops;
	priv->cdev->owner = THIS_MODULE;

	ret = cdev_add(priv->cdev, priv->devno, 1);
	if (ret) {
		kobject_put(&priv->cdev->kobj);
		rnpgbe_uart_free_id(id);
		kfree(priv);
		return ret;
	}

	priv->device = device_create(rnpgbe_uart_global.class, NULL,
				     priv->devno, priv, "%s%d",
				     RNPGBE_UART_DEV_NAME, id);
	if (IS_ERR(priv->device)) {
		ret = PTR_ERR(priv->device);
	} else {
		ret = device_create_file(priv->device, &dev_attr_bdf);
		if (ret)
			device_destroy(rnpgbe_uart_global.class, priv->devno);
	}

	if (ret) {
		cdev_del(priv->cdev);
		rnpgbe_uart_free_id(id);
		kfree(priv);
		return ret;
	}

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	list_add_tail(&priv->list, &rnpgbe_uart_global.device_list);
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);

	pr_info("%s: UART console redirect initialized for %s (BAR2+%04x, id=%d)\n",
		RNPGBE_UART_DRV_NAME, pci_name(pdev), priv->bar_offset, id);

	return 0;
}

void rnpgbe_uart_exit(struct pci_dev *pdev, struct rnpgbe_hw *hw)
{
	struct rnpgbe_uart_private *priv = NULL, *tmp;
	unsigned long flags;

	if (PCI_FUNC(pdev->devfn) != 0)
		return;

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	list_for_each_entry(tmp, &rnpgbe_uart_global.device_list, list) {
		if (tmp->pdev == pdev) {
			priv = tmp;
			list_del(&priv->list);
			break;
		}
	}
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);

	if (!priv)
		return;

	/* Mark the device as going away under open_lock so that a
	 * concurrent open()/release() sees a consistent state and will no
	 * longer touch BAR memory (which the caller unmaps right after we
	 * return). New opens fail, and the last release() frees the memory.
	 */
	mutex_lock(&priv->open_lock);
	WRITE_ONCE(priv->removed, true);
	WRITE_ONCE(priv->polling, 0);
	mutex_unlock(&priv->open_lock);

	cancel_delayed_work_sync(&priv->poll_work);

	/* Serialize against any in-flight BAR access before the BAR is unmapped. */
	spin_lock_irqsave(&priv->lock, flags);
	spin_unlock_irqrestore(&priv->lock, flags);

	device_remove_file(priv->device, &dev_attr_bdf);
	device_destroy(rnpgbe_uart_global.class, priv->devno);
	cdev_del(priv->cdev);
	rnpgbe_uart_free_id(priv->device_id);

	/* Wake any blocked reader so it observes priv->removed and returns. */
	wake_up_interruptible(&priv->rx_wait);

	/* Drop the device_list reference; frees memory when no file is open. */
	kref_put(&priv->kref, rnpgbe_uart_priv_free);

	pr_info("%s: UART console redirect exited for %s\n",
		RNPGBE_UART_DRV_NAME, pci_name(pdev));
}

int rnpgbe_uart_is_open(struct pci_dev *pdev)
{
	struct rnpgbe_uart_private *priv;
	unsigned long flags;
	int open;

	spin_lock_irqsave(&rnpgbe_uart_global.list_lock, flags);
	list_for_each_entry(priv, &rnpgbe_uart_global.device_list, list) {
		if (priv->pdev == pdev) {
			kref_get(&priv->kref);
			spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);
			mutex_lock(&priv->open_lock);
			open = priv->open_count > 0;
			mutex_unlock(&priv->open_lock);
			kref_put(&priv->kref, rnpgbe_uart_priv_free);
			return open;
		}
	}
	spin_unlock_irqrestore(&rnpgbe_uart_global.list_lock, flags);
	return 0;
}
