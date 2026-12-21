// SPDX-License-Identifier: GPL-2.0-only
/*
 * MHI Userspace Client Interface (UCI) for SAHARA and EFS channels.
 * Exposes /dev/mhi_sahara (MHI_EE_SBL ch 2/3) and /dev/mhi_efs (MHI_EE_AMSS ch 10/11)
 * matching Android vendor_file_contexts (/dev/mhi_.* -> vendor_mhi_device).
 */

#include <linux/kernel.h>
#include <linux/kref.h>
#include <linux/list.h>
#include <linux/mhi.h>
#include <linux/miscdevice.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define MHI_UCI_DEFAULT_MTU	32768
#define MHI_UCI_RX_RING_DEPTH	16

struct uci_rx_buf {
	struct list_head node;
	size_t len;
	size_t off;
	u8 data[];
};

struct uci_dev {
	struct kref kref;
	struct miscdevice misc;
	struct mhi_device *mhi_dev;
	struct mutex lock;
	spinlock_t rx_lock;
	spinlock_t tx_lock;
	wait_queue_head_t rx_wq;
	wait_queue_head_t tx_wq;
	struct list_head rx_list;
	struct uci_rx_buf *cur_buf;
	size_t mtu;
	int open_cnt;
	bool enabled;
};

static void uci_dev_release(struct kref *kref)
{
	struct uci_dev *udev = container_of(kref, struct uci_dev, kref);

	mutex_destroy(&udev->lock);
	kfree(udev);
}

static int uci_queue_rx_buf(struct uci_dev *udev, struct uci_rx_buf *rbuf)
{
	rbuf->len = 0;
	rbuf->off = 0;
	return mhi_queue_buf(udev->mhi_dev, DMA_FROM_DEVICE, rbuf->data,
			     udev->mtu, MHI_EOT);
}

static int uci_open(struct inode *inode, struct file *filp)
{
	struct miscdevice *misc = filp->private_data;
	struct uci_dev *udev = container_of(misc, struct uci_dev, misc);
	int ret = 0, i, nbufs;

	mutex_lock(&udev->lock);
	if (!udev->enabled) {
		mutex_unlock(&udev->lock);
		return -ENODEV;
	}

	if (udev->open_cnt == 0) {
		ret = mhi_prepare_for_transfer(udev->mhi_dev);
		if (ret) {
			dev_err(&udev->mhi_dev->dev,
				"mhi_prepare_for_transfer failed: %d\n", ret);
			mutex_unlock(&udev->lock);
			return ret;
		}

		nbufs = mhi_get_free_desc_count(udev->mhi_dev, DMA_FROM_DEVICE);
		if (nbufs > MHI_UCI_RX_RING_DEPTH)
			nbufs = MHI_UCI_RX_RING_DEPTH;
		if (nbufs <= 0)
			nbufs = 4;

		for (i = 0; i < nbufs; i++) {
			struct uci_rx_buf *rbuf;

			rbuf = kmalloc(sizeof(*rbuf) + udev->mtu, GFP_KERNEL);
			if (!rbuf)
				break;
			ret = uci_queue_rx_buf(udev, rbuf);
			if (ret) {
				kfree(rbuf);
				break;
			}
		}
		if (i == 0) {
			mhi_unprepare_from_transfer(udev->mhi_dev);
			mutex_unlock(&udev->lock);
			return ret ? ret : -ENOMEM;
		}
		dev_info(&udev->mhi_dev->dev, "uci_open: queued %d rx bufs (mtu=%zu)\n",
			 i, udev->mtu);
	}

	kref_get(&udev->kref);
	udev->open_cnt++;
	filp->private_data = udev;
	mutex_unlock(&udev->lock);
	return 0;
}

static int uci_release(struct inode *inode, struct file *filp)
{
	struct uci_dev *udev = filp->private_data;
	struct uci_rx_buf *rbuf, *tmp;

	mutex_lock(&udev->lock);
	udev->open_cnt--;
	if (udev->open_cnt == 0) {
		dev_info(&udev->mhi_dev->dev, "uci_release: closing channel\n");
		if (udev->enabled)
			mhi_unprepare_from_transfer(udev->mhi_dev);

		spin_lock_bh(&udev->rx_lock);
		list_for_each_entry_safe(rbuf, tmp, &udev->rx_list, node) {
			list_del(&rbuf->node);
			kfree(rbuf);
		}
		kfree(udev->cur_buf);
		udev->cur_buf = NULL;
		spin_unlock_bh(&udev->rx_lock);
	}
	mutex_unlock(&udev->lock);

	kref_put(&udev->kref, uci_dev_release);
	return 0;
}

static __poll_t uci_poll(struct file *filp, poll_table *wait)
{
	struct uci_dev *udev = filp->private_data;
	__poll_t mask = 0;

	poll_wait(filp, &udev->rx_wq, wait);
	poll_wait(filp, &udev->tx_wq, wait);

	spin_lock_bh(&udev->rx_lock);
	if (!udev->enabled) {
		mask |= EPOLLERR | EPOLLHUP;
	} else if (udev->cur_buf || !list_empty(&udev->rx_list)) {
		mask |= EPOLLIN | EPOLLRDNORM;
	}
	spin_unlock_bh(&udev->rx_lock);

	spin_lock_bh(&udev->tx_lock);
	if (!udev->enabled) {
		mask |= EPOLLERR | EPOLLHUP;
	} else if (mhi_get_free_desc_count(udev->mhi_dev, DMA_TO_DEVICE) > 0) {
		mask |= EPOLLOUT | EPOLLWRNORM;
	}
	spin_unlock_bh(&udev->tx_lock);

	return mask;
}

static ssize_t uci_read(struct file *filp, char __user *ubuf,
			size_t count, loff_t *ppos)
{
	struct uci_dev *udev = filp->private_data;
	struct uci_rx_buf *rbuf;
	size_t to_copy;
	int ret;

	if (!count)
		return 0;

	spin_lock_bh(&udev->rx_lock);
	while (!udev->cur_buf && list_empty(&udev->rx_list)) {
		if (!udev->enabled) {
			spin_unlock_bh(&udev->rx_lock);
			return -ENODEV;
		}
		if (filp->f_flags & O_NONBLOCK) {
			spin_unlock_bh(&udev->rx_lock);
			return -EAGAIN;
		}
		spin_unlock_bh(&udev->rx_lock);

		ret = wait_event_interruptible(udev->rx_wq,
					       !udev->enabled ||
					       !list_empty(&udev->rx_list));
		if (ret)
			return ret;

		spin_lock_bh(&udev->rx_lock);
	}

	if (!udev->cur_buf) {
		udev->cur_buf = list_first_entry(&udev->rx_list,
						 struct uci_rx_buf, node);
		list_del(&udev->cur_buf->node);
	}
	rbuf = udev->cur_buf;
	to_copy = min(count, rbuf->len - rbuf->off);
	spin_unlock_bh(&udev->rx_lock);

	if (copy_to_user(ubuf, rbuf->data + rbuf->off, to_copy))
		return -EFAULT;

	spin_lock_bh(&udev->rx_lock);
	rbuf->off += to_copy;
	if (rbuf->off >= rbuf->len) {
		udev->cur_buf = NULL;
		if (udev->enabled) {
			ret = uci_queue_rx_buf(udev, rbuf);
			if (ret)
				kfree(rbuf);
		} else {
			kfree(rbuf);
		}
	}
	spin_unlock_bh(&udev->rx_lock);

	return to_copy;
}

static ssize_t uci_write(struct file *filp, const char __user *ubuf,
			 size_t count, loff_t *ppos)
{
	struct uci_dev *udev = filp->private_data;
	size_t bytes_xfered = 0;
	int ret, nr_avail;

	if (!count)
		return 0;

	while (count) {
		size_t xfer_size;
		void *kbuf;
		enum mhi_flags flags;

		ret = wait_event_interruptible(udev->tx_wq,
			!udev->enabled ||
			(nr_avail = mhi_get_free_desc_count(udev->mhi_dev,
							    DMA_TO_DEVICE)) > 0);
		if (ret)
			return bytes_xfered ? bytes_xfered : ret;
		if (!udev->enabled)
			return bytes_xfered ? bytes_xfered : -ENODEV;

		xfer_size = min(count, udev->mtu);
		kbuf = kmalloc(xfer_size, GFP_KERNEL);
		if (!kbuf)
			return bytes_xfered ? bytes_xfered : -ENOMEM;

		if (copy_from_user(kbuf, ubuf, xfer_size)) {
			kfree(kbuf);
			return bytes_xfered ? bytes_xfered : -EFAULT;
		}

		spin_lock_bh(&udev->tx_lock);
		if (!udev->enabled) {
			spin_unlock_bh(&udev->tx_lock);
			kfree(kbuf);
			return bytes_xfered ? bytes_xfered : -ENODEV;
		}

		if (nr_avail > 1 && (count - xfer_size) > 0)
			flags = MHI_CHAIN;
		else
			flags = MHI_EOT;

		ret = mhi_queue_buf(udev->mhi_dev, DMA_TO_DEVICE, kbuf,
				    xfer_size, flags);
		spin_unlock_bh(&udev->tx_lock);

		if (ret) {
			kfree(kbuf);
			return bytes_xfered ? bytes_xfered : ret;
		}
		{
			static int tx_log;
			if (tx_log < 12) {
				u32 h0 = xfer_size >= 4 ? *(u32 *)kbuf : 0;
				u32 h1 = xfer_size >= 8 ? *((u32 *)kbuf + 1) : 0;
				dev_info(&udev->mhi_dev->dev, "uci_write[%d]: %zuB hdr=%08x %08x\n",
					 tx_log++, xfer_size, h0, h1);
			}
		}

		bytes_xfered += xfer_size;
		count -= xfer_size;
		ubuf += xfer_size;
	}

	return bytes_xfered;
}

static const struct file_operations uci_fops = {
	.owner = THIS_MODULE,
	.open = uci_open,
	.release = uci_release,
	.read = uci_read,
	.write = uci_write,
	.poll = uci_poll,
};

static void uci_ul_xfer_cb(struct mhi_device *mhi_dev,
			   struct mhi_result *mhi_result)
{
	struct uci_dev *udev = dev_get_drvdata(&mhi_dev->dev);

	kfree(mhi_result->buf_addr);
	if (udev)
		wake_up_interruptible(&udev->tx_wq);
}

static void uci_dl_xfer_cb(struct mhi_device *mhi_dev,
			   struct mhi_result *mhi_result)
{
	struct uci_dev *udev = dev_get_drvdata(&mhi_dev->dev);
	struct uci_rx_buf *rbuf = container_of(mhi_result->buf_addr,
					       struct uci_rx_buf, data);

	if (!udev || mhi_result->transaction_status == -ENOTCONN) {
		kfree(rbuf);
		if (udev)
			wake_up_interruptible(&udev->rx_wq);
		return;
	}

	if (mhi_result->transaction_status &&
	    mhi_result->transaction_status != -EOVERFLOW) {
		kfree(rbuf);
		return;
	}

	rbuf->len = mhi_result->bytes_xferd;
	rbuf->off = 0;
	{
		static int rx_log;
		if (rx_log < 12) {
			u32 h0 = rbuf->len >= 4 ? *(u32 *)rbuf->data : 0;
			u32 h1 = rbuf->len >= 8 ? *((u32 *)rbuf->data + 1) : 0;
			dev_info(&mhi_dev->dev, "uci_dl[%d]: %zuB st=%d hdr=%08x %08x\n",
				 rx_log++, rbuf->len, mhi_result->transaction_status, h0, h1);
		}
	}

	spin_lock_bh(&udev->rx_lock);
	if (udev->enabled)
		list_add_tail(&rbuf->node, &udev->rx_list);
	else
		kfree(rbuf);
	spin_unlock_bh(&udev->rx_lock);

	wake_up_interruptible(&udev->rx_wq);
}

static int uci_probe(struct mhi_device *mhi_dev, const struct mhi_device_id *id)
{
	struct uci_dev *udev;
	const char *dev_name_str = (const char *)id->driver_data;
	int ret;

	udev = kzalloc(sizeof(*udev), GFP_KERNEL);
	if (!udev)
		return -ENOMEM;

	kref_init(&udev->kref);
	udev->mhi_dev = mhi_dev;
	mutex_init(&udev->lock);
	spin_lock_init(&udev->rx_lock);
	spin_lock_init(&udev->tx_lock);
	init_waitqueue_head(&udev->rx_wq);
	init_waitqueue_head(&udev->tx_wq);
	INIT_LIST_HEAD(&udev->rx_list);
	udev->mtu = mhi_dev->mhi_cntrl->mru ? mhi_dev->mhi_cntrl->mru : MHI_UCI_DEFAULT_MTU;
	if (udev->mtu > MHI_UCI_DEFAULT_MTU)
		udev->mtu = MHI_UCI_DEFAULT_MTU;
	udev->enabled = true;

	udev->misc.minor = MISC_DYNAMIC_MINOR;
	udev->misc.name = dev_name_str;
	udev->misc.fops = &uci_fops;
	udev->misc.mode = 0660;

	dev_set_drvdata(&mhi_dev->dev, udev);

	ret = misc_register(&udev->misc);
	if (ret) {
		dev_err(&mhi_dev->dev, "failed to register /dev/%s: %d\n",
			dev_name_str, ret);
		dev_set_drvdata(&mhi_dev->dev, NULL);
		kref_put(&udev->kref, uci_dev_release);
		return ret;
	}

	dev_info(&mhi_dev->dev, "registered /dev/%s (mtu=%zu)\n",
		 dev_name_str, udev->mtu);
	return 0;
}

static void uci_remove(struct mhi_device *mhi_dev)
{
	struct uci_dev *udev = dev_get_drvdata(&mhi_dev->dev);

	if (!udev)
		return;

	mutex_lock(&udev->lock);
	spin_lock_bh(&udev->rx_lock);
	spin_lock_bh(&udev->tx_lock);
	udev->enabled = false;
	spin_unlock_bh(&udev->tx_lock);
	spin_unlock_bh(&udev->rx_lock);
	wake_up_interruptible_all(&udev->rx_wq);
	wake_up_interruptible_all(&udev->tx_wq);
	mutex_unlock(&udev->lock);

	misc_deregister(&udev->misc);
	dev_set_drvdata(&mhi_dev->dev, NULL);
	kref_put(&udev->kref, uci_dev_release);
}

static const struct mhi_device_id mhi_uci_match_table[] = {
	{ .chan = "SAHARA", .driver_data = (kernel_ulong_t)"mhi_sahara" },
	{ .chan = "EFS", .driver_data = (kernel_ulong_t)"mhi_efs" },
	{},
};
MODULE_DEVICE_TABLE(mhi, mhi_uci_match_table);

static struct mhi_driver mhi_uci_driver = {
	.id_table = mhi_uci_match_table,
	.probe = uci_probe,
	.remove = uci_remove,
	.ul_xfer_cb = uci_ul_xfer_cb,
	.dl_xfer_cb = uci_dl_xfer_cb,
	.driver = {
		.name = "mhi_uci",
	},
};

module_mhi_driver(mhi_uci_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MHI UCI char driver for Sahara and EFS channels");
