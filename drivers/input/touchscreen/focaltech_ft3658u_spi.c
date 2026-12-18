// SPDX-License-Identifier: GPL-2.0-only
/*
 * FocalTech FT3658U SPI touchscreen driver for Xiaomi POCO F4 (munch)
 *
 * Protocol, chip ID (0x5652, boot ID 0x56B2), Kermit CRC-16 (0x8408),
 * and 10-finger touch packet layout verified against downstream
 * focaltech_3658u and mainline ft8756 bringup.
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/input/touchscreen.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/spi/spi.h>
#include <linux/workqueue.h>

#include <drm/drm_panel.h>

#define FT3658U_SPI_BUF_LEN		128
#define FT3658U_MAX_RETRIES		3
#define FT3658U_ID_RETRIES		20
#define FT3658U_CS_HIGH_DELAY_US	150

#define FT3658U_DATA_CRC_EN		0x20
#define FT3658U_WRITE_CMD		0x00
#define FT3658U_READ_CMD		(0x80 | FT3658U_DATA_CRC_EN)
#define FT3658U_SPI_DUMMY_BYTES		3

#define FT3658U_REG_TOUCH_DATA		0x01
#define FT3658U_REG_CHIP_ID_L		0x9F
#define FT3658U_REG_CHIP_ID_H		0xA3
#define FT3658U_REG_POWER_MODE		0xA5
#define FT3658U_REG_POWER_MODE_SLEEP	0x03

#define FT3658U_CHIP_ID			0x5652
#define FT3658U_NO_DATA_1		0xEF
#define FT3658U_NO_DATA_2		0xFF

#define FT3658U_MAX_FINGERS		10
#define FT3658U_ONE_TCH_LEN		6
/* reg 0x01: [0]=gesture/status, [1]=point_num, [2..61]=10*6 point bytes */
#define FT3658U_POINT_DATA_LEN		(FT3658U_MAX_FINGERS * FT3658U_ONE_TCH_LEN + 2)

#define FT3658U_DEFAULT_MAX_X		1080
#define FT3658U_DEFAULT_MAX_Y		2400
#define FT3658U_MAX_PRESSURE		255

static bool ft3658u_debug;
module_param_named(debug, ft3658u_debug, bool, 0644);
MODULE_PARM_DESC(debug, "Log raw SPI touch packets");

static unsigned int ft3658u_poll_ms;
module_param_named(poll, ft3658u_poll_ms, uint, 0644);
MODULE_PARM_DESC(poll, "Optional polling interval in ms (0 = IRQ only)");

struct ft3658u_ts {
	struct spi_device *spi;
	struct device *dev;
	struct input_dev *input;
	struct touchscreen_properties prop;

	struct regulator_bulk_data supplies[2];
	struct gpio_desc *reset_gpio;
	int irq;

	struct mutex bus_lock;
	u8 *tx_buf;
	u8 *rx_buf;

	struct drm_panel_follower panel_follower;
	bool has_panel_follower;
	bool irq_enabled;
	struct delayed_work poll_work;
};

static u16 ft3658u_crc16(const u8 *data, size_t len)
{
	u16 crc = 0xFFFF;
	size_t i;
	int j;

	for (i = 0; i < len; i++) {
		crc ^= data[i];
		for (j = 0; j < 8; j++)
			crc = (crc & 1) ? ((crc >> 1) ^ 0x8408) : (crc >> 1);
	}
	return crc;
}

static int ft3658u_spi_write(struct ft3658u_ts *ts, u8 reg,
			     const u8 *data, size_t datalen)
{
	struct spi_transfer xfer = { };
	struct spi_message msg;
	size_t txlen = 0;
	int ret = -EIO;
	int i;

	if (datalen + 9 > FT3658U_SPI_BUF_LEN)
		return -EINVAL;

	mutex_lock(&ts->bus_lock);

	memset(ts->tx_buf, 0, FT3658U_SPI_BUF_LEN);
	memset(ts->rx_buf, 0, FT3658U_SPI_BUF_LEN);

	ts->tx_buf[txlen++] = reg;
	ts->tx_buf[txlen++] = FT3658U_WRITE_CMD;
	ts->tx_buf[txlen++] = (datalen >> 8) & 0xFF;
	ts->tx_buf[txlen++] = datalen & 0xFF;
	if (datalen > 0) {
		txlen += FT3658U_SPI_DUMMY_BYTES;
		memcpy(&ts->tx_buf[txlen], data, datalen);
		txlen += datalen;
	}

	xfer.tx_buf = ts->tx_buf;
	xfer.rx_buf = ts->rx_buf;
	xfer.len = txlen;
	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);

	for (i = 0; i < FT3658U_MAX_RETRIES; i++) {
		ret = spi_sync(ts->spi, &msg);
		if (!ret && (ts->rx_buf[3] & 0xA0) == 0)
			break;
		ret = ret ? ret : -EIO;
		usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
	}

	usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
	mutex_unlock(&ts->bus_lock);
	return ret;
}

static int ft3658u_spi_read(struct ft3658u_ts *ts, u8 reg,
			    u8 *val, size_t val_len)
{
	struct spi_transfer xfer = { };
	struct spi_message msg;
	size_t dp, txlen;
	u16 crc_calc, crc_read;
	int ret = -EIO;
	int i;

	if (val_len + 9 > FT3658U_SPI_BUF_LEN)
		return -EINVAL;

	mutex_lock(&ts->bus_lock);

	memset(ts->tx_buf, 0, FT3658U_SPI_BUF_LEN);
	memset(ts->rx_buf, 0, FT3658U_SPI_BUF_LEN);

	ts->tx_buf[0] = reg;
	ts->tx_buf[1] = FT3658U_READ_CMD;
	ts->tx_buf[2] = (val_len >> 8) & 0xFF;
	ts->tx_buf[3] = val_len & 0xFF;
	dp = 4 + FT3658U_SPI_DUMMY_BYTES;
	txlen = dp + val_len + 2; /* +2 for Kermit CRC-16 */

	xfer.tx_buf = ts->tx_buf;
	xfer.rx_buf = ts->rx_buf;
	xfer.len = txlen;
	spi_message_init(&msg);
	spi_message_add_tail(&xfer, &msg);

	for (i = 0; i < FT3658U_MAX_RETRIES; i++) {
		ret = spi_sync(ts->spi, &msg);
		if (ret) {
			usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
			continue;
		}

		if ((ts->rx_buf[3] & 0xA0) != 0) {
			ret = -EIO;
			usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
			continue;
		}

		crc_calc = ft3658u_crc16(&ts->rx_buf[dp], val_len);
		crc_read = ((u16)ts->rx_buf[txlen - 1] << 8) | ts->rx_buf[txlen - 2];
		if (crc_calc != crc_read) {
			dev_dbg(ts->dev, "CRC mismatch on reg 0x%02x: calc=0x%04x read=0x%04x\n",
				reg, crc_calc, crc_read);
			ret = -EIO;
			usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
			continue;
		}

		memcpy(val, &ts->rx_buf[dp], val_len);
		ret = 0;
		break;
	}

	usleep_range(FT3658U_CS_HIGH_DELAY_US, FT3658U_CS_HIGH_DELAY_US + 50);
	mutex_unlock(&ts->bus_lock);
	return ret;
}

static void ft3658u_reset(struct ft3658u_ts *ts)
{
	/* reset-gpios is GPIO_ACTIVE_LOW: 1 = assert low, 0 = release high */
	gpiod_set_value_cansleep(ts->reset_gpio, 1);
	usleep_range(2000, 3000);
	gpiod_set_value_cansleep(ts->reset_gpio, 0);
	msleep(200);
}

static int ft3658u_wait_tp_valid(struct ft3658u_ts *ts, u16 *chip_id_out)
{
	u8 id_h = FT3658U_NO_DATA_1;
	u8 id_l = FT3658U_NO_DATA_1;
	int i, ret;

	for (i = 0; i < FT3658U_ID_RETRIES; i++) {
		ret = ft3658u_spi_read(ts, FT3658U_REG_CHIP_ID_H, &id_h, 1);
		if (!ret && id_h != FT3658U_NO_DATA_1 && id_h != FT3658U_NO_DATA_2 && id_h != 0x00) {
			ret = ft3658u_spi_read(ts, FT3658U_REG_CHIP_ID_L, &id_l, 1);
			if (!ret) {
				*chip_id_out = ((u16)id_h << 8) | id_l;
				return 0;
			}
		}
		msleep(20);
	}

	*chip_id_out = ((u16)id_h << 8) | id_l;
	return -ETIMEDOUT;
}

static void ft3658u_report(struct ft3658u_ts *ts)
{
	struct input_dev *input = ts->input;
	u8 buf[FT3658U_POINT_DATA_LEN];
	u8 point_num, flag, id, area, pressure;
	u16 x, y;
	int ret, i;
	bool valid_any = false;

	ret = ft3658u_spi_read(ts, FT3658U_REG_TOUCH_DATA, buf, sizeof(buf));
	if (ret)
		return;

	if (ft3658u_debug)
		print_hex_dump_bytes("ft3658u: ", DUMP_PREFIX_OFFSET, buf, 16);

	/* Ignore idle / invalid 0xEF / 0xFF packets */
	for (i = 0; i < 6; i++) {
		if (buf[i] != FT3658U_NO_DATA_1 && buf[i] != FT3658U_NO_DATA_2) {
			valid_any = true;
			break;
		}
	}
	if (!valid_any)
		return;

	point_num = buf[1] & 0x0F;
	if (point_num > FT3658U_MAX_FINGERS)
		return;

	for (i = 0; i < FT3658U_MAX_FINGERS; i++) {
		unsigned int base = 2 + i * FT3658U_ONE_TCH_LEN;

		id = buf[base + 2] >> 4;
		if (id >= FT3658U_MAX_FINGERS)
			break;

		flag = buf[base] >> 6;
		/* 0 = DOWN, 2 = CONTACT; 1 = UP (dropped by INPUT_MT_DROP_UNUSED) */
		if (flag == 0x0 || flag == 0x2) {
			x = ((u16)(buf[base] & 0x0F) << 8) | buf[base + 1];
			y = ((u16)(buf[base + 2] & 0x0F) << 8) | buf[base + 3];
			if (x > ts->prop.max_x || y > ts->prop.max_y)
				continue;

			pressure = buf[base + 4] ? buf[base + 4] : 1;
			area = (buf[base + 5] >> 4) ? (buf[base + 5] >> 4) : 1;

			input_mt_slot(input, id);
			input_mt_report_slot_state(input, MT_TOOL_FINGER, true);
			touchscreen_report_pos(input, &ts->prop, x, y, true);
			input_report_abs(input, ABS_MT_TOUCH_MAJOR, area);
			input_report_abs(input, ABS_MT_PRESSURE, pressure);
		}
	}

	input_mt_sync_frame(input);
	input_sync(input);
}

static irqreturn_t ft3658u_irq_handler(int irq, void *dev_id)
{
	struct ft3658u_ts *ts = dev_id;

	ft3658u_report(ts);
	return IRQ_HANDLED;
}

static void ft3658u_poll_work(struct work_struct *work)
{
	struct ft3658u_ts *ts = container_of(work, struct ft3658u_ts, poll_work.work);

	ft3658u_report(ts);
	if (ft3658u_poll_ms)
		schedule_delayed_work(&ts->poll_work, msecs_to_jiffies(ft3658u_poll_ms));
}

static int ft3658u_panel_prepared(struct drm_panel_follower *follower)
{
	struct ft3658u_ts *ts = container_of(follower, struct ft3658u_ts, panel_follower);

	if (!ts->irq_enabled) {
		ft3658u_reset(ts);
		enable_irq(ts->irq);
		ts->irq_enabled = true;
	}
	return 0;
}

static int ft3658u_panel_unpreparing(struct drm_panel_follower *follower)
{
	struct ft3658u_ts *ts = container_of(follower, struct ft3658u_ts, panel_follower);
	u8 sleep_cmd = FT3658U_REG_POWER_MODE_SLEEP;

	if (ts->irq_enabled) {
		disable_irq(ts->irq);
		ts->irq_enabled = false;
	}
	ft3658u_spi_write(ts, FT3658U_REG_POWER_MODE, &sleep_cmd, 1);
	return 0;
}

static const struct drm_panel_follower_funcs ft3658u_panel_follower_funcs = {
	.panel_prepared = ft3658u_panel_prepared,
	.panel_unpreparing = ft3658u_panel_unpreparing,
};

static void ft3658u_disable_regulators(void *data)
{
	struct ft3658u_ts *ts = data;

	regulator_bulk_disable(ARRAY_SIZE(ts->supplies), ts->supplies);
}

static int ft3658u_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct ft3658u_ts *ts;
	u16 chip_id = 0;
	u8 fw_ver = 0;
	int ret;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->tx_buf = devm_kzalloc(dev, FT3658U_SPI_BUF_LEN, GFP_KERNEL);
	ts->rx_buf = devm_kzalloc(dev, FT3658U_SPI_BUF_LEN, GFP_KERNEL);
	if (!ts->tx_buf || !ts->rx_buf)
		return -ENOMEM;

	mutex_init(&ts->bus_lock);
	ts->spi = spi;
	ts->dev = dev;
	ts->irq = spi->irq;
	spi_set_drvdata(spi, ts);

	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	ret = spi_setup(spi);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to setup SPI\n");

	/* Hold reset low across power cycle */
	ts->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ts->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ts->reset_gpio),
				     "Failed to get reset-gpios\n");

	ts->supplies[0].supply = "vdd";
	ts->supplies[1].supply = "vcc-i2c";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to get touch supplies\n");

	/* Power-cycle rails so FT3658U cleanly boots from internal flash */
	ret = regulator_bulk_enable(ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return ret;
	regulator_bulk_disable(ARRAY_SIZE(ts->supplies), ts->supplies);
	msleep(30);
	ret = regulator_bulk_enable(ARRAY_SIZE(ts->supplies), ts->supplies);
	if (ret)
		return ret;
	usleep_range(10000, 11000);

	ret = devm_add_action_or_reset(dev, ft3658u_disable_regulators, ts);
	if (ret)
		return ret;

	ft3658u_reset(ts);

	ret = ft3658u_wait_tp_valid(ts, &chip_id);
	if (ret) {
		dev_err(dev, "FT3658U did not respond after reset (last ID=0x%04x)\n", chip_id);
		return -ENODEV;
	}

	ft3658u_spi_read(ts, 0xA6, &fw_ver, 1);
	dev_info(dev, "FocalTech FT3658U detected: chip_id=0x%04x fw_ver=0x%02x\n",
		 chip_id, fw_ver);

	ts->input = devm_input_allocate_device(dev);
	if (!ts->input)
		return -ENOMEM;

	ts->input->name = "FocalTech FT3658U Touchscreen";
	ts->input->id.bustype = BUS_SPI;
	ts->input->dev.parent = dev;
	input_set_drvdata(ts->input, ts);

	input_set_abs_params(ts->input, ABS_MT_POSITION_X, 0, FT3658U_DEFAULT_MAX_X - 1, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_POSITION_Y, 0, FT3658U_DEFAULT_MAX_Y - 1, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(ts->input, ABS_MT_PRESSURE, 0, FT3658U_MAX_PRESSURE, 0, 0);

	touchscreen_parse_properties(ts->input, true, &ts->prop);

	ret = input_mt_init_slots(ts->input, FT3658U_MAX_FINGERS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to init MT slots\n");

	ret = input_register_device(ts->input);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to register input device\n");

	ret = devm_request_threaded_irq(dev, ts->irq, NULL, ft3658u_irq_handler,
					IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
					dev_name(dev), ts);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to request touch IRQ %d\n", ts->irq);
	ts->irq_enabled = true;

	if (drm_is_panel_follower(dev)) {
		ts->panel_follower.funcs = &ft3658u_panel_follower_funcs;
		ret = devm_drm_panel_add_follower(dev, &ts->panel_follower);
		if (!ret)
			ts->has_panel_follower = true;
	}

	INIT_DELAYED_WORK(&ts->poll_work, ft3658u_poll_work);
	if (ft3658u_poll_ms)
		schedule_delayed_work(&ts->poll_work, msecs_to_jiffies(ft3658u_poll_ms));

	return 0;
}

static void ft3658u_remove(struct spi_device *spi)
{
	struct ft3658u_ts *ts = spi_get_drvdata(spi);

	cancel_delayed_work_sync(&ts->poll_work);
}

static const struct spi_device_id ft3658u_spi_ids[] = {
	{ "ft3658u-spi", 0 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(spi, ft3658u_spi_ids);

static const struct of_device_id ft3658u_of_match[] = {
	{ .compatible = "focaltech,ft3658u-spi" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, ft3658u_of_match);

static struct spi_driver ft3658u_driver = {
	.driver = {
		.name = "focaltech-ft3658u-spi",
		.of_match_table = ft3658u_of_match,
	},
	.probe = ft3658u_probe,
	.remove = ft3658u_remove,
	.id_table = ft3658u_spi_ids,
};
module_spi_driver(ft3658u_driver);

MODULE_DESCRIPTION("FocalTech FT3658U SPI touchscreen driver for Xiaomi POCO F4 (munch)");
MODULE_LICENSE("GPL");
