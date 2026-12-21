// SPDX-License-Identifier: GPL-2.0
/*
 * GalaxyCore GC02M1 2MP 1-lane MIPI D-PHY CMOS image sensor driver
 * Extracted register sequence for Xiaomi POCO F4 (munch) rear macro lens.
 */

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

#define GC02M1_REG_PAGE			0xfe
#define GC02M1_REG_CHIP_ID_H		0xf0
#define GC02M1_REG_CHIP_ID_L		0xf1
#define GC02M1_CHIP_ID			0x02e0

#define GC02M1_REG_STREAM		0x3e
#define GC02M1_STREAM_OFF		0x00
#define GC02M1_STREAM_ON		0x90

#define GC02M1_REG_EXPOSURE_H		0x03
#define GC02M1_REG_EXPOSURE_L		0x04
#define GC02M1_EXPOSURE_MIN		4
#define GC02M1_EXPOSURE_DEFAULT		1149
#define GC02M1_EXPOSURE_MARGIN		16

#define GC02M1_REG_VTS_H		0x41
#define GC02M1_REG_VTS_L		0x42
#define GC02M1_VTS_MAX			0x3fff

#define GC02M1_REG_DGAIN_H		0xb1
#define GC02M1_REG_DGAIN_L		0xb2
#define GC02M1_REG_AGAIN		0xb6

#define GC02M1_GAIN_MIN			1024
#define GC02M1_GAIN_MAX			12288
#define GC02M1_GAIN_DEFAULT		2048

#define GC02M1_WIDTH			1600
#define GC02M1_HEIGHT			1200
#define GC02M1_HTS			2192
#define GC02M1_VTS_DEF			1268
#define GC02M1_PIXEL_RATE		67200000ULL
#define GC02M1_LINK_FREQ		336000000ULL
#define GC02M1_XVCLK_FREQ		19200000

struct gc02m1_reg {
	u8 addr;
	u8 val;
};

static const char * const gc02m1_supply_names[] = {
	"dovdd",
	"avdd",
};

static const s64 gc02m1_link_freq_menu[] = {
	GC02M1_LINK_FREQ,
};

static const u32 gc02m1_again_table[16] = {
	1024, 1536, 2035, 2519,
	3165, 3626, 4147, 4593,
	5095, 5697, 6270, 6714,
	7210, 7686, 8214, 10337,
};

static const struct gc02m1_reg gc02m1_init_regs[] = {
	{ 0xfc, 0x01 }, { 0xf4, 0x41 }, { 0xf5, 0xc0 }, { 0xf6, 0x44 },
	{ 0xf8, 0x46 }, { 0xf9, 0x82 }, { 0xfa, 0x00 }, { 0xfd, 0x80 },
	{ 0xfc, 0x81 }, { 0xfe, 0x03 }, { 0x01, 0x0b }, { 0xf7, 0x01 },
	{ 0xfc, 0x80 }, { 0xfc, 0x80 }, { 0xfc, 0x80 }, { 0xfc, 0x8e },
	{ 0xfe, 0x00 }, { 0x87, 0x09 }, { 0xee, 0x72 }, { 0xfe, 0x01 },
	{ 0x8c, 0x90 }, { 0xfe, 0x00 }, { 0x90, 0x00 }, { 0x03, 0x04 },
	{ 0x04, 0x7d }, { 0x41, 0x04 }, { 0x42, 0xf4 }, { 0x05, 0x04 },
	{ 0x06, 0x48 }, { 0x07, 0x00 }, { 0x08, 0x18 }, { 0x9d, 0x18 },
	{ 0x09, 0x00 }, { 0x0a, 0x02 }, { 0x0d, 0x04 }, { 0x0e, 0xbc },
	{ 0x17, 0x80 }, { 0x19, 0x04 }, { 0x24, 0x00 }, { 0x56, 0x20 },
	{ 0x5b, 0x00 }, { 0x5e, 0x01 }, { 0x21, 0x3c }, { 0x44, 0x20 },
	{ 0xcc, 0x01 }, { 0x1a, 0x04 }, { 0x1f, 0x11 }, { 0x27, 0x30 },
	{ 0x2b, 0x00 }, { 0x33, 0x00 }, { 0x53, 0x90 }, { 0xe6, 0x50 },
	{ 0x39, 0x07 }, { 0x43, 0x04 }, { 0x46, 0x2a }, { 0x7c, 0xa0 },
	{ 0xd0, 0xbe }, { 0xd1, 0x60 }, { 0xd2, 0x40 }, { 0xd3, 0xf3 },
	{ 0xde, 0x1d }, { 0xcd, 0x05 }, { 0xce, 0x6f }, { 0xfc, 0x88 },
	{ 0xfe, 0x10 }, { 0xfe, 0x00 }, { 0xfc, 0x8e }, { 0xfe, 0x00 },
	{ 0xfe, 0x00 }, { 0xfe, 0x00 }, { 0xfe, 0x00 }, { 0xfc, 0x88 },
	{ 0xfe, 0x10 }, { 0xfe, 0x00 }, { 0xfc, 0x8e }, { 0xfe, 0x04 },
	{ 0xe0, 0x01 }, { 0xfe, 0x00 }, { 0xfe, 0x01 }, { 0x53, 0x44 },
	{ 0x87, 0x53 }, { 0x89, 0x03 }, { 0xfe, 0x00 }, { 0xb0, 0x74 },
	{ 0xb1, 0x04 }, { 0xb2, 0x00 }, { 0xb6, 0x00 }, { 0xfe, 0x04 },
	{ 0xd8, 0x00 }, { 0xc0, 0x40 }, { 0xc0, 0x00 }, { 0xc0, 0x00 },
	{ 0xc0, 0x00 }, { 0xc0, 0x60 }, { 0xc0, 0x00 }, { 0xc0, 0xc0 },
	{ 0xc0, 0x2a }, { 0xc0, 0x80 }, { 0xc0, 0x00 }, { 0xc0, 0x00 },
	{ 0xc0, 0x40 }, { 0xc0, 0xa0 }, { 0xc0, 0x00 }, { 0xc0, 0x90 },
	{ 0xc0, 0x19 }, { 0xc0, 0xc0 }, { 0xc0, 0x00 }, { 0xc0, 0xd0 },
	{ 0xc0, 0x2f }, { 0xc0, 0xe0 }, { 0xc0, 0x00 }, { 0xc0, 0x90 },
	{ 0xc0, 0x39 }, { 0xc0, 0x00 }, { 0xc0, 0x01 }, { 0xc0, 0x20 },
	{ 0xc0, 0x04 }, { 0xc0, 0x20 }, { 0xc0, 0x01 }, { 0xc0, 0xe0 },
	{ 0xc0, 0x0f }, { 0xc0, 0x40 }, { 0xc0, 0x01 }, { 0xc0, 0xe0 },
	{ 0xc0, 0x1a }, { 0xc0, 0x60 }, { 0xc0, 0x01 }, { 0xc0, 0x20 },
	{ 0xc0, 0x25 }, { 0xc0, 0x80 }, { 0xc0, 0x01 }, { 0xc0, 0xa0 },
	{ 0xc0, 0x2c }, { 0xc0, 0xa0 }, { 0xc0, 0x01 }, { 0xc0, 0xe0 },
	{ 0xc0, 0x32 }, { 0xc0, 0xc0 }, { 0xc0, 0x01 }, { 0xc0, 0x20 },
	{ 0xc0, 0x38 }, { 0xc0, 0xe0 }, { 0xc0, 0x01 }, { 0xc0, 0x60 },
	{ 0xc0, 0x3c }, { 0xc0, 0x00 }, { 0xc0, 0x02 }, { 0xc0, 0xa0 },
	{ 0xc0, 0x40 }, { 0xc0, 0x80 }, { 0xc0, 0x02 }, { 0xc0, 0x18 },
	{ 0xc0, 0x5c }, { 0xfe, 0x00 }, { 0x9f, 0x10 }, { 0xfe, 0x00 },
	{ 0x26, 0x20 }, { 0xfe, 0x01 }, { 0x40, 0x22 }, { 0x46, 0x7f },
	{ 0x49, 0x0f }, { 0x4a, 0xf0 }, { 0xfe, 0x04 }, { 0x14, 0x80 },
	{ 0x15, 0x80 }, { 0x16, 0x80 }, { 0x17, 0x80 }, { 0xfe, 0x01 },
	{ 0x41, 0x20 }, { 0x4c, 0x00 }, { 0x4d, 0x0c }, { 0x44, 0x08 },
	{ 0x48, 0x03 }, { 0xfe, 0x01 }, { 0x90, 0x01 }, { 0x91, 0x00 },
	{ 0x92, 0x06 }, { 0x93, 0x00 }, { 0x94, 0x06 }, { 0x95, 0x04 },
	{ 0x96, 0xb0 }, { 0x97, 0x06 }, { 0x98, 0x40 }, { 0xfe, 0x03 },
	{ 0x01, 0x23 }, { 0x03, 0xce }, { 0x04, 0x48 }, { 0x15, 0x00 },
	{ 0x21, 0x10 }, { 0x22, 0x05 }, { 0x23, 0x20 }, { 0x25, 0x20 },
	{ 0x26, 0x08 }, { 0x29, 0x06 }, { 0x2a, 0x0a }, { 0x2b, 0x08 },
	{ 0xfe, 0x01 }, { 0x8c, 0x10 }, { 0xfe, 0x00 }, { 0x3e, 0x00 },
};

struct gc02m1 {
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *analogue_gain;
	struct clk *xvclk;
	struct gpio_desc *reset_gpio;
	struct regulator_bulk_data supplies[ARRAY_SIZE(gc02m1_supply_names)];
	struct mutex mutex;
	bool streaming;
};

static inline struct gc02m1 *to_gc02m1(struct v4l2_subdev *sd)
{
	return container_of(sd, struct gc02m1, sd);
}

static int gc02m1_write_reg(struct i2c_client *client, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };

	if (i2c_master_send(client, buf, sizeof(buf)) != sizeof(buf))
		return -EIO;
	return 0;
}

static int gc02m1_read_reg(struct i2c_client *client, u8 reg, u8 *val)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = client->addr,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = client->addr,
			.flags = I2C_M_RD,
			.len = 1,
			.buf = val,
		},
	};

	if (i2c_transfer(client->adapter, msgs, ARRAY_SIZE(msgs)) != ARRAY_SIZE(msgs))
		return -EIO;
	return 0;
}

static int gc02m1_write_regs(struct i2c_client *client,
			     const struct gc02m1_reg *regs, size_t count)
{
	size_t i;
	int ret;

	for (i = 0; i < count; i++) {
		ret = gc02m1_write_reg(client, regs[i].addr, regs[i].val);
		if (ret) {
			dev_err(&client->dev, "reg 0x%02x=0x%02x failed: %d\n",
				regs[i].addr, regs[i].val, ret);
			return ret;
		}
	}
	return 0;
}

static int gc02m1_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc02m1 *gc = to_gc02m1(sd);
	int ret;

	if (gc->reset_gpio)
		gpiod_set_value_cansleep(gc->reset_gpio, 1);

	ret = regulator_bulk_enable(ARRAY_SIZE(gc02m1_supply_names), gc->supplies);
	if (ret) {
		dev_err(dev, "failed to enable regulators: %d\n", ret);
		return ret;
	}

	ret = clk_prepare_enable(gc->xvclk);
	if (ret) {
		dev_err(dev, "failed to enable xvclk: %d\n", ret);
		regulator_bulk_disable(ARRAY_SIZE(gc02m1_supply_names), gc->supplies);
		return ret;
	}

	usleep_range(2000, 3000);
	if (gc->reset_gpio)
		gpiod_set_value_cansleep(gc->reset_gpio, 0);
	usleep_range(5000, 7000);

	return 0;
}

static int gc02m1_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc02m1 *gc = to_gc02m1(sd);

	if (gc->reset_gpio)
		gpiod_set_value_cansleep(gc->reset_gpio, 1);

	clk_disable_unprepare(gc->xvclk);
	regulator_bulk_disable(ARRAY_SIZE(gc02m1_supply_names), gc->supplies);

	return 0;
}

static int gc02m1_set_gain(struct i2c_client *client, u32 gain)
{
	u32 idx, dgain;
	int ret;

	gain = clamp_t(u32, gain, GC02M1_GAIN_MIN, GC02M1_GAIN_MAX);
	for (idx = ARRAY_SIZE(gc02m1_again_table) - 1; idx > 0; idx--) {
		if (gain >= gc02m1_again_table[idx])
			break;
	}
	dgain = clamp_t(u32, (gain * 1024U) / gc02m1_again_table[idx], 1024U, 16380U);

	ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
	if (!ret)
		ret = gc02m1_write_reg(client, GC02M1_REG_AGAIN, idx);
	if (!ret)
		ret = gc02m1_write_reg(client, GC02M1_REG_DGAIN_H, (dgain >> 8) & 0x3f);
	if (!ret)
		ret = gc02m1_write_reg(client, GC02M1_REG_DGAIN_L, dgain & 0xfc);
	return ret;
}

static int gc02m1_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct gc02m1 *gc = container_of(ctrl->handler, struct gc02m1, ctrl_handler);
	struct i2c_client *client = v4l2_get_subdevdata(&gc->sd);
	s64 max_exp;
	int ret = 0;

	if (ctrl->id == V4L2_CID_VBLANK) {
		max_exp = GC02M1_HEIGHT + ctrl->val - GC02M1_EXPOSURE_MARGIN;
		__v4l2_ctrl_modify_range(gc->exposure, gc->exposure->minimum,
					 max_exp, gc->exposure->step,
					 min_t(s64, gc->exposure->default_value, max_exp));
	}

	if (!pm_runtime_get_if_in_use(&client->dev))
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_EXPOSURE:
		ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
		if (!ret)
			ret = gc02m1_write_reg(client, GC02M1_REG_EXPOSURE_H,
					       (ctrl->val >> 8) & 0x3f);
		if (!ret)
			ret = gc02m1_write_reg(client, GC02M1_REG_EXPOSURE_L,
					       ctrl->val & 0xff);
		break;
	case V4L2_CID_ANALOGUE_GAIN:
		ret = gc02m1_set_gain(client, ctrl->val);
		break;
	case V4L2_CID_VBLANK: {
		u32 vts = GC02M1_HEIGHT + ctrl->val;

		ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
		if (!ret)
			ret = gc02m1_write_reg(client, GC02M1_REG_VTS_H,
					       (vts >> 8) & 0x3f);
		if (!ret)
			ret = gc02m1_write_reg(client, GC02M1_REG_VTS_L,
					       vts & 0xff);
		break;
	}
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_put(&client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops gc02m1_ctrl_ops = {
	.s_ctrl = gc02m1_set_ctrl,
};

static void gc02m1_fill_format(struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = GC02M1_WIDTH;
	fmt->height = GC02M1_HEIGHT;
	fmt->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int gc02m1_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	if (code->index > 0)
		return -EINVAL;
	code->code = MEDIA_BUS_FMT_SRGGB10_1X10;
	return 0;
}

static int gc02m1_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	if (fse->index > 0 || fse->code != MEDIA_BUS_FMT_SRGGB10_1X10)
		return -EINVAL;
	fse->min_width = GC02M1_WIDTH;
	fse->max_width = GC02M1_WIDTH;
	fse->min_height = GC02M1_HEIGHT;
	fse->max_height = GC02M1_HEIGHT;
	return 0;
}

static int gc02m1_get_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	gc02m1_fill_format(&fmt->format);
	return 0;
}

static int gc02m1_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	gc02m1_fill_format(&fmt->format);
	return 0;
}

static int gc02m1_start_streaming(struct gc02m1 *gc)
{
	struct i2c_client *client = v4l2_get_subdevdata(&gc->sd);
	int ret;

	ret = gc02m1_write_regs(client, gc02m1_init_regs,
				ARRAY_SIZE(gc02m1_init_regs));
	if (ret)
		return ret;

	ret = __v4l2_ctrl_handler_setup(&gc->ctrl_handler);
	if (ret)
		return ret;

	ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
	if (ret)
		return ret;
	ret = gc02m1_write_reg(client, GC02M1_REG_STREAM, GC02M1_STREAM_ON);
	if (ret)
		return ret;
	return gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
}

static int gc02m1_stop_streaming(struct gc02m1 *gc)
{
	struct i2c_client *client = v4l2_get_subdevdata(&gc->sd);
	int ret;

	ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
	if (ret)
		return ret;
	ret = gc02m1_write_reg(client, GC02M1_REG_STREAM, GC02M1_STREAM_OFF);
	if (ret)
		return ret;
	return gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
}

static int gc02m1_set_stream(struct v4l2_subdev *sd, int enable)
{
	struct gc02m1 *gc = to_gc02m1(sd);
	struct i2c_client *client = v4l2_get_subdevdata(sd);
	int ret = 0;

	mutex_lock(&gc->mutex);
	if (gc->streaming == !!enable) {
		mutex_unlock(&gc->mutex);
		return 0;
	}

	if (enable) {
		ret = pm_runtime_resume_and_get(&client->dev);
		if (ret < 0)
			goto err_unlock;
		ret = gc02m1_start_streaming(gc);
		if (ret) {
			pm_runtime_put(&client->dev);
			goto err_unlock;
		}
	} else {
		gc02m1_stop_streaming(gc);
		pm_runtime_put(&client->dev);
	}

	gc->streaming = !!enable;

err_unlock:
	mutex_unlock(&gc->mutex);
	return ret;
}

static int __maybe_unused gc02m1_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc02m1 *gc = to_gc02m1(sd);

	if (pm_runtime_suspended(dev))
		return 0;

	if (gc->streaming)
		gc02m1_stop_streaming(gc);

	return gc02m1_power_off(dev);
}

static int __maybe_unused gc02m1_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct gc02m1 *gc = to_gc02m1(sd);
	int ret;

	if (pm_runtime_suspended(dev))
		return 0;

	ret = gc02m1_power_on(dev);
	if (ret)
		return ret;

	if (gc->streaming) {
		ret = gc02m1_start_streaming(gc);
		if (ret) {
			gc02m1_power_off(dev);
			return ret;
		}
	}

	return 0;
}

static const struct v4l2_subdev_video_ops gc02m1_video_ops = {
	.s_stream = gc02m1_set_stream,
};

static const struct v4l2_subdev_pad_ops gc02m1_pad_ops = {
	.enum_mbus_code = gc02m1_enum_mbus_code,
	.enum_frame_size = gc02m1_enum_frame_size,
	.get_fmt = gc02m1_get_pad_format,
	.set_fmt = gc02m1_set_pad_format,
};

static const struct v4l2_subdev_ops gc02m1_subdev_ops = {
	.video = &gc02m1_video_ops,
	.pad = &gc02m1_pad_ops,
};

static int gc02m1_init_controls(struct gc02m1 *gc)
{
	struct v4l2_ctrl_handler *hdl = &gc->ctrl_handler;
	struct i2c_client *client = v4l2_get_subdevdata(&gc->sd);
	struct v4l2_fwnode_device_properties props;
	s64 hblank = GC02M1_HTS - GC02M1_WIDTH;
	s64 vblank_def = GC02M1_VTS_DEF - GC02M1_HEIGHT;
	s64 vblank_max = GC02M1_VTS_MAX - GC02M1_HEIGHT;
	s64 exp_max = GC02M1_VTS_DEF - GC02M1_EXPOSURE_MARGIN;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 8);
	if (ret)
		return ret;

	hdl->lock = &gc->mutex;

	gc->link_freq = v4l2_ctrl_new_int_menu(hdl, NULL, V4L2_CID_LINK_FREQ,
					       ARRAY_SIZE(gc02m1_link_freq_menu) - 1,
					       0, gc02m1_link_freq_menu);
	if (gc->link_freq)
		gc->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	gc->pixel_rate = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_PIXEL_RATE,
					   GC02M1_PIXEL_RATE, GC02M1_PIXEL_RATE,
					   1, GC02M1_PIXEL_RATE);

	gc->hblank = v4l2_ctrl_new_std(hdl, NULL, V4L2_CID_HBLANK,
				       hblank, hblank, 1, hblank);
	if (gc->hblank)
		gc->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	gc->vblank = v4l2_ctrl_new_std(hdl, &gc02m1_ctrl_ops, V4L2_CID_VBLANK,
				       vblank_def, vblank_max, 1, vblank_def);

	gc->exposure = v4l2_ctrl_new_std(hdl, &gc02m1_ctrl_ops, V4L2_CID_EXPOSURE,
					 GC02M1_EXPOSURE_MIN, exp_max, 1,
					 GC02M1_EXPOSURE_DEFAULT);

	gc->analogue_gain = v4l2_ctrl_new_std(hdl, &gc02m1_ctrl_ops,
					      V4L2_CID_ANALOGUE_GAIN,
					      GC02M1_GAIN_MIN, GC02M1_GAIN_MAX,
					      1, GC02M1_GAIN_DEFAULT);

	if (hdl->error) {
		ret = hdl->error;
		goto err_free;
	}

	ret = v4l2_fwnode_device_parse(&client->dev, &props);
	if (ret)
		goto err_free;

	ret = v4l2_ctrl_new_fwnode_properties(hdl, &gc02m1_ctrl_ops, &props);
	if (ret)
		goto err_free;

	gc->sd.ctrl_handler = hdl;
	return 0;

err_free:
	v4l2_ctrl_handler_free(hdl);
	return ret;
}

static int gc02m1_identify(struct gc02m1 *gc)
{
	struct i2c_client *client = v4l2_get_subdevdata(&gc->sd);
	u8 hi = 0, lo = 0;
	u16 id;
	int ret;

	ret = gc02m1_write_reg(client, GC02M1_REG_PAGE, 0x00);
	if (ret)
		return ret;
	ret = gc02m1_read_reg(client, GC02M1_REG_CHIP_ID_H, &hi);
	if (ret)
		return ret;
	ret = gc02m1_read_reg(client, GC02M1_REG_CHIP_ID_L, &lo);
	if (ret)
		return ret;

	id = ((u16)hi << 8) | lo;
	if (id != GC02M1_CHIP_ID) {
		dev_err(&client->dev, "chip id mismatch: got 0x%04x, expected 0x%04x\n",
			id, GC02M1_CHIP_ID);
		return -ENXIO;
	}

	dev_info(&client->dev, "detected GC02M1 (id 0x%04x)\n", id);
	return 0;
}

static int gc02m1_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct gc02m1 *gc;
	unsigned int i;
	int ret;

	gc = devm_kzalloc(dev, sizeof(*gc), GFP_KERNEL);
	if (!gc)
		return -ENOMEM;

	v4l2_i2c_subdev_init(&gc->sd, client, &gc02m1_subdev_ops);

	gc->xvclk = devm_clk_get(dev, "xvclk");
	if (IS_ERR(gc->xvclk))
		return dev_err_probe(dev, PTR_ERR(gc->xvclk), "failed to get xvclk\n");

	ret = clk_set_rate(gc->xvclk, GC02M1_XVCLK_FREQ);
	if (ret)
		dev_warn(dev, "failed to set xvclk rate: %d\n", ret);

	gc->reset_gpio = devm_gpiod_get_optional(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(gc->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(gc->reset_gpio), "failed to get reset gpio\n");

	for (i = 0; i < ARRAY_SIZE(gc02m1_supply_names); i++)
		gc->supplies[i].supply = gc02m1_supply_names[i];

	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(gc02m1_supply_names),
				      gc->supplies);
	if (ret)
		return dev_err_probe(dev, ret, "failed to get regulators\n");

	mutex_init(&gc->mutex);

	ret = gc02m1_power_on(dev);
	if (ret)
		goto err_destroy_mutex;

	ret = gc02m1_identify(gc);
	if (ret)
		goto err_power_off;

	ret = gc02m1_init_controls(gc);
	if (ret)
		goto err_power_off;

	gc->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	gc->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	gc->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&gc->sd.entity, 1, &gc->pad);
	if (ret)
		goto err_free_ctrl;

	ret = v4l2_async_register_subdev_sensor(&gc->sd);
	if (ret)
		goto err_clean_entity;

	pm_runtime_set_active(dev);
	pm_runtime_enable(dev);
	pm_runtime_idle(dev);

	return 0;

err_clean_entity:
	media_entity_cleanup(&gc->sd.entity);
err_free_ctrl:
	v4l2_ctrl_handler_free(&gc->ctrl_handler);
err_power_off:
	gc02m1_power_off(dev);
err_destroy_mutex:
	mutex_destroy(&gc->mutex);
	return ret;
}

static void gc02m1_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct gc02m1 *gc = to_gc02m1(sd);

	v4l2_async_unregister_subdev(sd);
	media_entity_cleanup(&sd->entity);
	v4l2_ctrl_handler_free(&gc->ctrl_handler);
	pm_runtime_disable(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		gc02m1_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mutex_destroy(&gc->mutex);
}

static const struct dev_pm_ops gc02m1_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(gc02m1_suspend, gc02m1_resume)
	SET_RUNTIME_PM_OPS(gc02m1_power_off, gc02m1_power_on, NULL)
};

static const struct of_device_id gc02m1_of_match[] = {
	{ .compatible = "galaxycore,gc02m1" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, gc02m1_of_match);

static struct i2c_driver gc02m1_i2c_driver = {
	.driver = {
		.name = "gc02m1",
		.of_match_table = gc02m1_of_match,
		.pm = &gc02m1_pm_ops,
	},
	.probe = gc02m1_probe,
	.remove = gc02m1_remove,
};
module_i2c_driver(gc02m1_i2c_driver);

MODULE_DESCRIPTION("GalaxyCore GC02M1 sensor driver");
MODULE_LICENSE("GPL");
