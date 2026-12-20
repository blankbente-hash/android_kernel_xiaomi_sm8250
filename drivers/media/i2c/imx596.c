// SPDX-License-Identifier: GPL-2.0
/*
 * Sony IMX596 20MP Front Camera Sensor Driver (2592x1952 @ 30fps, 4-lane CSI-2)
 */

#include <asm/unaligned.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>

#define IMX596_REG_MODE_SELECT		0x0100
#define IMX596_MODE_STANDBY		0x00
#define IMX596_MODE_STREAMING		0x01

#define IMX596_REG_CHIP_ID		0x0016
#define IMX596_CHIP_ID			0x0596

#define IMX596_REG_EXPOSURE		0x0202
#define IMX596_EXPOSURE_MIN		16
#define IMX596_EXPOSURE_MARGIN		24
#define IMX596_EXPOSURE_STEP		1

#define IMX596_REG_ANALOG_GAIN		0x0204
#define IMX596_ANA_GAIN_MIN		0
#define IMX596_ANA_GAIN_MAX		992
#define IMX596_ANA_GAIN_DEFAULT		512

#define IMX596_REG_DIGITAL_GAIN		0x020e
#define IMX596_DGTL_GAIN_MIN		256
#define IMX596_DGTL_GAIN_MAX		4095
#define IMX596_DGTL_GAIN_DEFAULT	256

#define IMX596_REG_VTS			0x0340
#define IMX596_VTS_MAX			0xffff

#define IMX596_WIDTH			2592
#define IMX596_HEIGHT			1952
#define IMX596_HTS			4644
#define IMX596_VTS_DEF			6302
#define IMX596_LINK_FREQ		678400000ULL
#define IMX596_PIXEL_RATE		542720000ULL
#define IMX596_XVCLK_FREQ		19200000

struct imx596_reg {
	u16 addr;
	u8 val;
};

static const char * const imx596_supply_names[] = {
	"avdd",
	"dvdd",
	"dovdd",
};

static const s64 imx596_link_freq_menu[] = {
	IMX596_LINK_FREQ,
};

static const struct imx596_reg imx596_init_regs[] = {
	{ 0x0136, 0x13 }, { 0x0137, 0x33 }, { 0x321c, 0x00 }, { 0x33f0, 0x02 },
	{ 0x33f1, 0x03 }, { 0x0101, 0x00 }, { 0x32c8, 0x01 }, { 0x40a2, 0x01 },
	{ 0x441f, 0x01 }, { 0x4b20, 0x07 }, { 0x5abe, 0x3a }, { 0x5ac8, 0x3a },
	{ 0x5ad0, 0x3a }, { 0x5ada, 0x3a }, { 0x5c04, 0x00 }, { 0x5c05, 0x00 },
	{ 0x5c06, 0x00 }, { 0x5c0b, 0x00 }, { 0x5c0c, 0x00 }, { 0x5c0d, 0x00 },
	{ 0x5c0e, 0x00 }, { 0x5d55, 0x00 }, { 0x5d56, 0x00 }, { 0x6104, 0x0a },
	{ 0x6105, 0x0a }, { 0x6107, 0x0a }, { 0x610e, 0x07 }, { 0x610f, 0x07 },
	{ 0x6110, 0x07 }, { 0x6111, 0x07 }, { 0x6112, 0x07 }, { 0x6113, 0x07 },
	{ 0x6114, 0x07 }, { 0x6115, 0x07 }, { 0x611c, 0x0b }, { 0x611d, 0x07 },
	{ 0x611e, 0x09 }, { 0x611f, 0x07 }, { 0x6122, 0x09 }, { 0x612b, 0x07 },
	{ 0x612d, 0x07 }, { 0x612e, 0x07 }, { 0x612f, 0x07 }, { 0x6131, 0x07 },
	{ 0x6138, 0x0b }, { 0x6139, 0x07 }, { 0x613a, 0x0b }, { 0x613f, 0x07 },
	{ 0x6182, 0x01 }, { 0x6183, 0x01 }, { 0x6184, 0x01 }, { 0x6185, 0x01 },
	{ 0x6186, 0x01 }, { 0x6187, 0x01 }, { 0x6188, 0x01 }, { 0x6189, 0x01 },
	{ 0x618a, 0x01 }, { 0x618b, 0x01 }, { 0x618c, 0x01 }, { 0x618d, 0x01 },
	{ 0x618e, 0x01 }, { 0x618f, 0x01 }, { 0x6194, 0x01 }, { 0x6195, 0x01 },
	{ 0x6197, 0x01 }, { 0x6199, 0x01 }, { 0x619b, 0x01 }, { 0x619d, 0x01 },
	{ 0x61a2, 0x01 }, { 0x61a3, 0x01 }, { 0x61a5, 0x01 }, { 0x6205, 0x29 },
	{ 0x6207, 0x29 }, { 0x6209, 0x29 }, { 0x620b, 0x29 }, { 0x620d, 0x29 },
	{ 0x620f, 0x29 }, { 0x6211, 0x29 }, { 0x6213, 0x29 }, { 0x6215, 0x29 },
	{ 0x6217, 0x29 }, { 0x6219, 0x29 }, { 0x621b, 0x29 }, { 0x621d, 0x29 },
	{ 0x621f, 0x29 }, { 0x6221, 0x0a }, { 0x622b, 0x29 }, { 0x622d, 0x29 },
	{ 0x6231, 0x29 }, { 0x6235, 0x29 }, { 0x6239, 0x29 }, { 0x623d, 0x29 },
	{ 0x6249, 0x29 }, { 0x624b, 0x29 }, { 0x624f, 0x29 }, { 0x628f, 0x90 },
	{ 0x6291, 0x90 }, { 0x6293, 0x90 }, { 0x6295, 0x90 }, { 0x6297, 0x90 },
	{ 0x6299, 0x90 }, { 0x629b, 0x90 }, { 0x629d, 0x90 }, { 0x629f, 0x90 },
	{ 0x62a1, 0x90 }, { 0x62a3, 0x90 }, { 0x62a5, 0x90 }, { 0x62a7, 0x90 },
	{ 0x62a9, 0x90 }, { 0x62ab, 0x24 }, { 0x62b5, 0x90 }, { 0x62b7, 0x90 },
	{ 0x62bb, 0x90 }, { 0x62bf, 0x90 }, { 0x62c3, 0x90 }, { 0x62c7, 0x90 },
	{ 0x62d3, 0x90 }, { 0x62d5, 0x90 }, { 0x62d9, 0x90 }, { 0x6319, 0x90 },
	{ 0x631b, 0x90 }, { 0x631f, 0x90 }, { 0x6323, 0x90 }, { 0x636d, 0x28 },
	{ 0x636e, 0x2a }, { 0x636f, 0x29 }, { 0x6370, 0x29 }, { 0x6371, 0x0e },
	{ 0x6372, 0x0e }, { 0x6373, 0x28 }, { 0x6374, 0x0f }, { 0x6375, 0x1e },
	{ 0x6376, 0x0d }, { 0x637d, 0x2a }, { 0x637e, 0x2b }, { 0x637f, 0x2a },
	{ 0x6380, 0x2a }, { 0x6381, 0x28 }, { 0x6382, 0x29 }, { 0x6383, 0x2a },
	{ 0x6384, 0x27 }, { 0x6385, 0x1e }, { 0x6386, 0x1e }, { 0x638d, 0x28 },
	{ 0x638e, 0x32 }, { 0x638f, 0x28 }, { 0x6390, 0x32 }, { 0x6391, 0x29 },
	{ 0x6392, 0x2a }, { 0x6393, 0x28 }, { 0x6394, 0x29 }, { 0x6395, 0x1d },
	{ 0x6396, 0x1f }, { 0x639d, 0x28 }, { 0x639e, 0x32 }, { 0x639f, 0x28 },
	{ 0x63a0, 0x32 }, { 0x63a1, 0x2a }, { 0x63a2, 0x2b }, { 0x63a3, 0x28 },
	{ 0x63a4, 0x2a }, { 0x63a5, 0x1e }, { 0x63a6, 0x20 }, { 0x63ad, 0x28 },
	{ 0x63ae, 0x32 }, { 0x63af, 0x28 }, { 0x63b0, 0x1e }, { 0x63b4, 0x28 },
	{ 0x63b5, 0x32 }, { 0x63b6, 0x28 }, { 0x63b7, 0x1e }, { 0x63c9, 0x01 },
	{ 0x63da, 0x03 }, { 0x63de, 0x03 }, { 0x63ea, 0x05 }, { 0x63ed, 0x01 },
	{ 0x63ee, 0x04 }, { 0x63f8, 0x03 }, { 0x63fa, 0x03 }, { 0x63ff, 0x05 },
	{ 0x6401, 0x04 }, { 0x6403, 0x04 }, { 0x6404, 0x03 }, { 0x6405, 0x04 },
	{ 0x6406, 0x03 }, { 0x6407, 0x1f }, { 0x6408, 0x0e }, { 0x6409, 0x02 },
	{ 0x640a, 0x1f }, { 0x640b, 0x0d }, { 0x640c, 0x1f }, { 0x6417, 0x04 },
	{ 0x6418, 0x03 }, { 0x641a, 0x02 }, { 0x641b, 0x07 }, { 0x641c, 0x0d },
	{ 0x6427, 0x04 }, { 0x6428, 0x03 }, { 0x642a, 0x03 }, { 0x642b, 0x08 },
	{ 0x642c, 0x0c }, { 0x6437, 0x01 }, { 0x643a, 0x02 }, { 0x643b, 0x05 },
	{ 0x643c, 0x07 }, { 0x6446, 0x04 }, { 0x644d, 0x01 }, { 0x6499, 0x01 },
	{ 0x649a, 0x01 }, { 0x649b, 0x01 }, { 0x649c, 0x01 }, { 0x649d, 0x01 },
	{ 0x649e, 0x01 }, { 0x649f, 0x01 }, { 0x64a0, 0x01 }, { 0x64a7, 0x01 },
	{ 0x64a8, 0x01 }, { 0x64a9, 0x01 }, { 0x64aa, 0x01 }, { 0x64ab, 0x01 },
	{ 0x64ac, 0x01 }, { 0x64ad, 0x01 }, { 0x64ae, 0x01 }, { 0x64b5, 0x01 },
	{ 0x64b6, 0x01 }, { 0x64b7, 0x01 }, { 0x64b8, 0x01 }, { 0x64b9, 0x01 },
	{ 0x64ba, 0x01 }, { 0x64bb, 0x01 }, { 0x64bc, 0x01 }, { 0x64c3, 0x01 },
	{ 0x64c4, 0x01 }, { 0x64c5, 0x01 }, { 0x64c6, 0x01 }, { 0x64c7, 0x01 },
	{ 0x64c8, 0x01 }, { 0x64c9, 0x01 }, { 0x64ca, 0x01 }, { 0x64d1, 0x01 },
	{ 0x64d2, 0x01 }, { 0x64d3, 0x01 }, { 0x64d4, 0x01 }, { 0x64d8, 0x01 },
	{ 0x64d9, 0x01 }, { 0x64da, 0x01 }, { 0x64db, 0x01 }, { 0x651f, 0x1e },
	{ 0x6520, 0x1e }, { 0x6523, 0x1e }, { 0x6524, 0x1e }, { 0x6526, 0x1e },
	{ 0x6528, 0x1e }, { 0x6533, 0x1e }, { 0x6534, 0x1e }, { 0x6536, 0x1e },
	{ 0x6538, 0x1e }, { 0x666f, 0x15 }, { 0x6670, 0x15 }, { 0x6671, 0x15 },
	{ 0x6672, 0x15 }, { 0x6673, 0x15 }, { 0x6674, 0x15 }, { 0x6675, 0x15 },
	{ 0x6676, 0x15 }, { 0x6677, 0x15 }, { 0x6678, 0x15 }, { 0x6679, 0x15 },
	{ 0x667a, 0x15 }, { 0x667b, 0x15 }, { 0x667c, 0x15 }, { 0x6681, 0x15 },
	{ 0x6682, 0x15 }, { 0x6684, 0x15 }, { 0x6686, 0x15 }, { 0x6688, 0x15 },
	{ 0x668a, 0x15 }, { 0x668f, 0x15 }, { 0x6690, 0x15 }, { 0x6692, 0x15 },
	{ 0x66bd, 0x0a }, { 0x66be, 0x0a }, { 0x66ca, 0x0a }, { 0x66cb, 0x0a },
	{ 0x66d4, 0x0a }, { 0x66d7, 0x0a }, { 0x6a35, 0x36 }, { 0x6a36, 0x0e },
	{ 0x6a37, 0x36 }, { 0x6a38, 0x36 }, { 0x6a39, 0x36 }, { 0x6a3a, 0x36 },
	{ 0x6a3b, 0x36 }, { 0x6a3c, 0x0e }, { 0x6a3d, 0x36 }, { 0x6a3e, 0x36 },
	{ 0x6a3f, 0x36 }, { 0x6a40, 0x36 }, { 0x6a41, 0x36 }, { 0x7910, 0x00 },
	{ 0x8502, 0x01 }, { 0x8505, 0x00 }, { 0x8605, 0x01 }, { 0x9003, 0x02 },
	{ 0x9200, 0x86 }, { 0x9201, 0x08 }, { 0x9202, 0x86 }, { 0x9203, 0x09 },
	{ 0xbc77, 0x4c }, { 0xbc79, 0x7c }, { 0xbc7a, 0x06 }, { 0xbc7b, 0xe8 },
	{ 0xbc7c, 0x06 }, { 0xbc7d, 0x08 }, { 0xbc7e, 0x0f }, { 0xbc7f, 0x20 },
	{ 0xbc80, 0x06 }, { 0xbc81, 0xe8 }, { 0xbc82, 0x06 }, { 0xbc83, 0xe8 },
	{ 0xbc84, 0x06 }, { 0xbc85, 0xe8 }, { 0xbc86, 0x06 }, { 0xbc87, 0xe8 },
	{ 0xa015, 0x90 }, { 0xa016, 0x90 }, { 0xa017, 0x34 }, { 0xa018, 0xe8 },
	{ 0xa019, 0x50 }, { 0xa01a, 0x06 }, { 0xa165, 0x10 }, { 0xa16b, 0x10 },
	{ 0xa171, 0x10 }, { 0xa189, 0xc4 }, { 0xa18f, 0xc4 }, { 0xa195, 0xc4 },
	{ 0xa19b, 0x0b }, { 0xa1a1, 0x0b }, { 0xa1a7, 0x0b }, { 0xa337, 0x80 },
	{ 0xa339, 0x80 }, { 0xa33b, 0x80 }, { 0xa51d, 0x10 }, { 0xa520, 0x00 },
	{ 0xa905, 0x40 }, { 0xa90b, 0x00 }, { 0xaa08, 0xff }, { 0xaa0e, 0xff },
	{ 0xab11, 0x40 }, { 0xab1d, 0x40 }, { 0xad01, 0x70 }, { 0xad0d, 0x0b },
	{ 0xad0e, 0x00 }, { 0xad0f, 0x59 }, { 0xad10, 0x00 }, { 0xad11, 0x76 },
	{ 0xad13, 0x11 }, { 0xad15, 0xaf }, { 0xad17, 0xe7 }, { 0xad19, 0x0f },
	{ 0xad1a, 0x00 }, { 0xad1b, 0x69 }, { 0xad1c, 0x00 }, { 0xad1d, 0x89 },
};

static const struct imx596_reg imx596_mode_2592x1952_regs[] = {
	{ 0x0114, 0x03 }, { 0x0342, 0x12 }, { 0x0343, 0x24 }, { 0x0340, 0x18 },
	{ 0x0341, 0x9e }, { 0x0344, 0x00 }, { 0x0345, 0x00 }, { 0x0346, 0x00 },
	{ 0x0347, 0x00 }, { 0x0348, 0x14 }, { 0x0349, 0x3f }, { 0x034a, 0x0f },
	{ 0x034b, 0x3f }, { 0x0220, 0x62 }, { 0x0221, 0x11 }, { 0x0222, 0x01 },
	{ 0x0900, 0x01 }, { 0x0901, 0x22 }, { 0x0902, 0x08 }, { 0x30d8, 0x00 },
	{ 0x3200, 0x41 }, { 0x3201, 0x41 }, { 0x0408, 0x00 }, { 0x0409, 0x00 },
	{ 0x040a, 0x00 }, { 0x040b, 0x00 }, { 0x040c, 0x0a }, { 0x040d, 0x20 },
	{ 0x040e, 0x07 }, { 0x040f, 0xa0 }, { 0x034c, 0x0a }, { 0x034d, 0x20 },
	{ 0x034e, 0x07 }, { 0x034f, 0xa0 }, { 0x0301, 0x05 }, { 0x0303, 0x02 },
	{ 0x0305, 0x03 }, { 0x0306, 0x01 }, { 0x0307, 0x57 }, { 0x030b, 0x01 },
	{ 0x030d, 0x03 }, { 0x030e, 0x00 }, { 0x030f, 0xd4 }, { 0x32d3, 0x01 },
	{ 0x32d5, 0x00 }, { 0x32d6, 0x00 }, { 0x4000, 0x06 }, { 0x4001, 0x04 },
	{ 0x40a0, 0x03 }, { 0x40a1, 0x70 }, { 0x40a4, 0x00 }, { 0x40a5, 0x14 },
	{ 0x40b8, 0x04 }, { 0x40b9, 0x7e }, { 0x41a4, 0x00 }, { 0x0202, 0x18 },
	{ 0x0203, 0x86 }, { 0x0224, 0x01 }, { 0x0225, 0xf4 }, { 0x3116, 0x01 },
	{ 0x3117, 0xf4 }, { 0x0204, 0x00 }, { 0x0205, 0x00 }, { 0x020e, 0x01 },
	{ 0x020f, 0x00 }, { 0x0216, 0x00 }, { 0x0217, 0x00 }, { 0x0218, 0x01 },
	{ 0x0219, 0x00 }, { 0x3118, 0x00 }, { 0x3119, 0x00 }, { 0x311a, 0x01 },
	{ 0x311b, 0x00 }, { 0x3220, 0x01 }, { 0x0b06, 0x01 },
};

struct imx596 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrl_handler;

	struct clk *xvclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(imx596_supply_names)];

	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *again;
	struct v4l2_ctrl *dgain;

	struct mutex mutex;
	bool streaming;
};

static inline struct imx596 *to_imx596(struct v4l2_subdev *sd)
{
	return container_of(sd, struct imx596, sd);
}

static int imx596_read_reg(struct imx596 *imx596, u16 reg, u16 len, u32 *val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx596->sd);
	struct i2c_msg msgs[2];
	u8 addr_buf[2];
	u8 data_buf[4] = { 0 };
	int ret;

	if (len > 4)
		return -EINVAL;

	put_unaligned_be16(reg, addr_buf);
	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = sizeof(addr_buf);
	msgs[0].buf = addr_buf;
	msgs[1].addr = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = len;
	msgs[1].buf = &data_buf[4 - len];

	ret = i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret != ARRAY_SIZE(msgs))
		return -EIO;

	*val = get_unaligned_be32(data_buf);
	return 0;
}

static int imx596_write_reg(struct imx596 *imx596, u16 reg, u16 len, u32 val)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx596->sd);
	u8 buf[6];

	if (len > 4)
		return -EINVAL;

	put_unaligned_be16(reg, buf);
	put_unaligned_be32(val << (8 * (4 - len)), buf + 2);
	if (i2c_master_send(client, buf, len + 2) != len + 2)
		return -EIO;

	return 0;
}

static int imx596_write_regs(struct imx596 *imx596,
			     const struct imx596_reg *regs, size_t n)
{
	struct i2c_client *client = v4l2_get_subdevdata(&imx596->sd);
	size_t i;
	int ret;

	for (i = 0; i < n; i++) {
		ret = imx596_write_reg(imx596, regs[i].addr, 1, regs[i].val);
		if (ret) {
			dev_err(&client->dev, "write reg 0x%04x failed: %d\n",
				regs[i].addr, ret);
			return ret;
		}
	}
	return 0;
}

static int imx596_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx596 *imx596 = to_imx596(sd);
	int ret;

	gpiod_set_value_cansleep(imx596->reset_gpio, 1);

	ret = regulator_bulk_enable(ARRAY_SIZE(imx596_supply_names),
				    imx596->supplies);
	if (ret) {
		dev_err(dev, "failed to enable regulators: %d\n", ret);
		return ret;
	}

	ret = clk_prepare_enable(imx596->xvclk);
	if (ret) {
		dev_err(dev, "failed to enable xvclk: %d\n", ret);
		regulator_bulk_disable(ARRAY_SIZE(imx596_supply_names),
				       imx596->supplies);
		return ret;
	}

	usleep_range(1000, 1500);
	gpiod_set_value_cansleep(imx596->reset_gpio, 0);
	usleep_range(3000, 4000);

	return 0;
}

static int imx596_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx596 *imx596 = to_imx596(sd);

	gpiod_set_value_cansleep(imx596->reset_gpio, 1);
	clk_disable_unprepare(imx596->xvclk);
	regulator_bulk_disable(ARRAY_SIZE(imx596_supply_names),
			       imx596->supplies);
	return 0;
}

static int imx596_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct imx596 *imx596 = container_of(ctrl->handler, struct imx596,
					     ctrl_handler);
	struct i2c_client *client = v4l2_get_subdevdata(&imx596->sd);
	s64 exp_max;
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		exp_max = IMX596_HEIGHT + ctrl->val - IMX596_EXPOSURE_MARGIN;
		__v4l2_ctrl_modify_range(imx596->exposure,
					 imx596->exposure->minimum,
					 exp_max, imx596->exposure->step,
					 min_t(s64, imx596->exposure->val, exp_max));
	}

	if (!pm_runtime_get_if_in_use(&client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_ANALOGUE_GAIN:
		ret = imx596_write_reg(imx596, IMX596_REG_ANALOG_GAIN, 2, ctrl->val);
		break;
	case V4L2_CID_DIGITAL_GAIN:
		ret = imx596_write_reg(imx596, IMX596_REG_DIGITAL_GAIN, 2, ctrl->val);
		break;
	case V4L2_CID_EXPOSURE:
		ret = imx596_write_reg(imx596, IMX596_REG_EXPOSURE, 2, ctrl->val);
		break;
	case V4L2_CID_VBLANK:
		ret = imx596_write_reg(imx596, IMX596_REG_VTS, 2,
				       IMX596_HEIGHT + ctrl->val);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops imx596_ctrl_ops = {
	.s_ctrl = imx596_set_ctrl,
};

static void imx596_fill_fmt(struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = IMX596_WIDTH;
	fmt->height = IMX596_HEIGHT;
	fmt->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
}

static int imx596_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	return 0;
}

static int imx596_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index > 0 || fse->code != MEDIA_BUS_FMT_SRGGB10_1X10)
		return -EINVAL;
	fse->min_width = IMX596_WIDTH;
	fse->max_width = IMX596_WIDTH;
	fse->min_height = IMX596_HEIGHT;
	fse->max_height = IMX596_HEIGHT;
	return 0;
}

static int imx596_get_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct imx596 *imx596 = to_imx596(sd);

	mutex_lock(&imx596->mutex);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		fmt->format = *v4l2_subdev_get_try_format(sd, state, fmt->pad);
	else
		imx596_fill_fmt(&fmt->format);
	mutex_unlock(&imx596->mutex);
	return 0;
}

static int imx596_set_fmt(struct v4l2_subdev *sd,
			  struct v4l2_subdev_state *state,
			  struct v4l2_subdev_format *fmt)
{
	struct imx596 *imx596 = to_imx596(sd);

	mutex_lock(&imx596->mutex);
	imx596_fill_fmt(&fmt->format);
	if (fmt->which == V4L2_SUBDEV_FORMAT_TRY)
		*v4l2_subdev_get_try_format(sd, state, fmt->pad) = fmt->format;
	mutex_unlock(&imx596->mutex);
	return 0;
}

static int imx596_init_cfg(struct v4l2_subdev *sd,
			   struct v4l2_subdev_state *state)
{
	imx596_fill_fmt(v4l2_subdev_get_try_format(sd, state, 0));
	return 0;
}

static int imx596_start_streaming(struct imx596 *imx596)
{
	int ret;

	ret = imx596_write_regs(imx596, imx596_init_regs,
				ARRAY_SIZE(imx596_init_regs));
	if (ret)
		return ret;

	ret = imx596_write_regs(imx596, imx596_mode_2592x1952_regs,
				ARRAY_SIZE(imx596_mode_2592x1952_regs));
	if (ret)
		return ret;

	ret = __v4l2_ctrl_handler_setup(&imx596->ctrl_handler);
	if (ret)
		return ret;

	return imx596_write_reg(imx596, IMX596_REG_MODE_SELECT, 1,
				IMX596_MODE_STREAMING);
}

static int imx596_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct imx596 *imx596 = to_imx596(sd);
	struct i2c_client *client = v4l2_get_subdevdata(sd);
	int ret = 0;

	mutex_lock(&imx596->mutex);
	if (imx596->streaming == enable) {
		mutex_unlock(&imx596->mutex);
		return 0;
	}

	if (enable) {
		ret = pm_runtime_resume_and_get(&client->dev);
		if (ret < 0)
			goto err_unlock;

		ret = imx596_start_streaming(imx596);
		if (ret) {
			pm_runtime_put(&client->dev);
			goto err_unlock;
		}
	} else {
		imx596_write_reg(imx596, IMX596_REG_MODE_SELECT, 1,
				 IMX596_MODE_STANDBY);
		pm_runtime_put(&client->dev);
	}

	imx596->streaming = enable;

err_unlock:
	mutex_unlock(&imx596->mutex);
	return ret;
}

static int __maybe_unused imx596_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx596 *imx596 = to_imx596(sd);

	if (pm_runtime_suspended(dev))
		return 0;

	mutex_lock(&imx596->mutex);
	if (imx596->streaming)
		imx596_write_reg(imx596, IMX596_REG_MODE_SELECT, 1,
				 IMX596_MODE_STANDBY);
	imx596_power_off(dev);
	mutex_unlock(&imx596->mutex);
	return 0;
}

static int __maybe_unused imx596_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct imx596 *imx596 = to_imx596(sd);
	int ret = 0;

	if (pm_runtime_suspended(dev))
		return 0;

	mutex_lock(&imx596->mutex);
	ret = imx596_power_on(dev);
	if (!ret && imx596->streaming)
		ret = imx596_start_streaming(imx596);
	mutex_unlock(&imx596->mutex);
	return ret;
}

static const struct v4l2_subdev_video_ops imx596_video_ops = {
	.s_stream = imx596_set_stream,
};

static const struct v4l2_subdev_pad_ops imx596_pad_ops = {
	.init_cfg = imx596_init_cfg,
	.enum_mbus_code = imx596_enum_mbus_code,
	.enum_frame_size = imx596_enum_frame_size,
	.get_fmt = imx596_get_fmt,
	.set_fmt = imx596_set_fmt,
};

static const struct v4l2_subdev_ops imx596_subdev_ops = {
	.video = &imx596_video_ops,
	.pad = &imx596_pad_ops,
};

static int imx596_init_controls(struct imx596 *imx596)
{
	struct v4l2_ctrl_handler *hdl = &imx596->ctrl_handler;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 8);
	if (ret)
		return ret;

	hdl->lock = &imx596->mutex;

	imx596->link_freq = v4l2_ctrl_new_int_menu(hdl, &imx596_ctrl_ops,
						   V4L2_CID_LINK_FREQ, 0, 0,
						   imx596_link_freq_menu);
	if (imx596->link_freq)
		imx596->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx596->pixel_rate = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					       V4L2_CID_PIXEL_RATE,
					       IMX596_PIXEL_RATE,
					       IMX596_PIXEL_RATE, 1,
					       IMX596_PIXEL_RATE);
	if (imx596->pixel_rate)
		imx596->pixel_rate->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx596->hblank = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					   V4L2_CID_HBLANK,
					   IMX596_HTS - IMX596_WIDTH,
					   IMX596_HTS - IMX596_WIDTH, 1,
					   IMX596_HTS - IMX596_WIDTH);
	if (imx596->hblank)
		imx596->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	imx596->vblank = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					   V4L2_CID_VBLANK,
					   IMX596_VTS_DEF - IMX596_HEIGHT,
					   IMX596_VTS_MAX - IMX596_HEIGHT, 1,
					   IMX596_VTS_DEF - IMX596_HEIGHT);

	imx596->exposure = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     IMX596_EXPOSURE_MIN,
					     IMX596_VTS_DEF - IMX596_EXPOSURE_MARGIN,
					     IMX596_EXPOSURE_STEP, 4000);

	imx596->again = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					  V4L2_CID_ANALOGUE_GAIN,
					  IMX596_ANA_GAIN_MIN,
					  IMX596_ANA_GAIN_MAX, 1,
					  IMX596_ANA_GAIN_DEFAULT);

	imx596->dgain = v4l2_ctrl_new_std(hdl, &imx596_ctrl_ops,
					  V4L2_CID_DIGITAL_GAIN,
					  IMX596_DGTL_GAIN_MIN,
					  IMX596_DGTL_GAIN_MAX, 1,
					  IMX596_DGTL_GAIN_DEFAULT);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}

	imx596->sd.ctrl_handler = hdl;
	return 0;
}

static int imx596_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct imx596 *imx596;
	u32 val = 0;
	unsigned int i;
	int ret;

	imx596 = devm_kzalloc(dev, sizeof(*imx596), GFP_KERNEL);
	if (!imx596)
		return -ENOMEM;

	v4l2_i2c_subdev_init(&imx596->sd, client, &imx596_subdev_ops);
	mutex_init(&imx596->mutex);

	imx596->xvclk = devm_clk_get(dev, "xvclk");
	if (IS_ERR(imx596->xvclk))
		return dev_err_probe(dev, PTR_ERR(imx596->xvclk), "failed to get xvclk\n");

	ret = clk_set_rate(imx596->xvclk, IMX596_XVCLK_FREQ);
	if (ret)
		return dev_err_probe(dev, ret, "failed to set xvclk rate\n");

	imx596->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(imx596->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(imx596->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(imx596_supply_names); i++)
		imx596->supplies[i].supply = imx596_supply_names[i];

	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(imx596_supply_names),
				      imx596->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get regulators\n");

	ret = imx596_power_on(dev);
	if (ret)
		return ret;

	ret = imx596_read_reg(imx596, IMX596_REG_CHIP_ID, 2, &val);
	if (ret || val != IMX596_CHIP_ID) {
		dev_err(dev, "chip id mismatch: 0x%04x (ret=%d)\n", val, ret);
		ret = ret ?: -ENXIO;
		goto err_power_off;
	}
	dev_info(dev, "identified imx596 chip id 0x%04x\n", val);

	ret = imx596_init_controls(imx596);
	if (ret)
		goto err_power_off;

	imx596->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	imx596->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	imx596->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&imx596->sd.entity, 1, &imx596->pad);
	if (ret)
		goto err_free_ctrls;

	ret = v4l2_async_register_subdev_sensor(&imx596->sd);
	if (ret)
		goto err_media_cleanup;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	return 0;

err_media_cleanup:
	media_entity_cleanup(&imx596->sd.entity);
err_free_ctrls:
	v4l2_ctrl_handler_free(&imx596->ctrl_handler);
err_power_off:
	imx596_power_off(dev);
	mutex_destroy(&imx596->mutex);
	return ret;
}

static void imx596_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct imx596 *imx596 = to_imx596(sd);

	v4l2_async_unregister_subdev(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&imx596->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		imx596_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&imx596->mutex);
}

static const struct dev_pm_ops imx596_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(imx596_suspend, imx596_resume)
	SET_RUNTIME_PM_OPS(imx596_power_off, imx596_power_on, NULL)
};

static const struct of_device_id imx596_of_match[] = {
	{ .compatible = "sony,imx596" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, imx596_of_match);

static struct i2c_driver imx596_i2c_driver = {
	.driver = {
		.name = "imx596",
		.pm = &imx596_pm_ops,
		.of_match_table = imx596_of_match,
	},
	.probe = imx596_probe,
	.remove = imx596_remove,
};
module_i2c_driver(imx596_i2c_driver);

MODULE_DESCRIPTION("Sony IMX596 camera sensor driver");
MODULE_LICENSE("GPL");
