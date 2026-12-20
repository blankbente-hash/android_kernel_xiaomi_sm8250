// SPDX-License-Identifier: GPL-2.0-only
/*
 * DRM MIPI DSI panel driver for Xiaomi POCO F4 (munch)
 * Samsung E4 6.67" 1080x2400 120Hz DSC Command-Mode AMOLED
 * (l11r_38_08_0a_dsc_cmd)
 *
 * DCS initialization sequence and VESA DSC 1.1 parameters verified against
 * downstream dsi-panel-l11r-38-08-0a-dsc-cmd.dtsi and sibling ams667xx01.
 */

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/workqueue.h>

#include <video/mipi_display.h>

#include <drm/display/drm_dsc.h>
#include <drm/display/drm_dsc_helper.h>
#include <drm/drm_crtc.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

struct samsung_l11r {
	struct drm_panel panel;
	struct drm_connector *connector;
	struct mipi_dsi_device *dsi;
	struct regulator_bulk_data supplies[3];
	struct gpio_desc *reset_gpio;
	enum drm_panel_orientation orientation;
	struct mutex bl_lock;
	struct delayed_work dimming_work;
	unsigned long next_bl_report;
	bool lit;
	bool prepared;
	bool enabled;
};

static inline struct samsung_l11r *to_samsung_l11r(struct drm_panel *panel)
{
	return container_of(panel, struct samsung_l11r, panel);
}

static const struct drm_display_mode samsung_l11r_modes[] = {
	{
		/* 1080x2400 @ 120Hz (preferred, avoids 60Hz E4 flicker) */
		.clock = (1080 + 16 + 8 + 8) * (2400 + 4 + 4 + 8) * 120 / 1000,
		.hdisplay = 1080,
		.hsync_start = 1080 + 16,
		.hsync_end = 1080 + 16 + 8,
		.htotal = 1080 + 16 + 8 + 8,
		.vdisplay = 2400,
		.vsync_start = 2400 + 4,
		.vsync_end = 2400 + 4 + 4,
		.vtotal = 2400 + 4 + 4 + 8,
		.width_mm = 70,
		.height_mm = 155,
		.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED,
	},
	{
		/* 1080x2400 @ 60Hz */
		.clock = (1080 + 16 + 8 + 8) * (2400 + 600 + 32 + 560) * 60 / 1000,
		.hdisplay = 1080,
		.hsync_start = 1080 + 16,
		.hsync_end = 1080 + 16 + 8,
		.htotal = 1080 + 16 + 8 + 8,
		.vdisplay = 2400,
		.vsync_start = 2400 + 600,
		.vsync_end = 2400 + 600 + 32,
		.vtotal = 2400 + 600 + 32 + 560,
		.width_mm = 70,
		.height_mm = 155,
		.type = DRM_MODE_TYPE_DRIVER,
	},
};

static int samsung_l11r_get_current_vrefresh(struct samsung_l11r *ctx)
{
	struct drm_connector *connector = ctx->connector;
	struct drm_crtc_state *crtc_state;
	unsigned int i;

	if (!connector || !connector->state || !connector->state->crtc)
		return 120;

	crtc_state = connector->state->crtc->state;
	if (!crtc_state)
		return 120;

	for (i = 0; i < ARRAY_SIZE(samsung_l11r_modes); i++) {
		if (drm_mode_match(&crtc_state->mode,
				   &samsung_l11r_modes[i],
				   DRM_MODE_MATCH_TIMINGS | DRM_MODE_MATCH_CLOCK))
			return drm_mode_vrefresh(&samsung_l11r_modes[i]);
	}

	return 120;
}

static void samsung_l11r_reset(struct samsung_l11r *ctx)
{
	/* Matches downstream qcom,mdss-dsi-reset-sequence = <0 12>, <1 10> */
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	usleep_range(12000, 13000);
	gpiod_set_value_cansleep(ctx->reset_gpio, 0);
	usleep_range(10000, 11000);
}

static int samsung_l11r_on(struct samsung_l11r *ctx)
{
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	int vrefresh = samsung_l11r_get_current_vrefresh(ctx);
	int ret;

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;

	/* 1. Sleep Out */
	ret = mipi_dsi_dcs_exit_sleep_mode(dsi);
	if (ret < 0) {
		dev_err(dev, "Failed to exit sleep mode: %d\n", ret);
		return ret;
	}
	usleep_range(10000, 11000);

	/* 3.1 TE (Vsync) On */
	ret = mipi_dsi_dcs_set_tear_on(dsi, MIPI_DSI_DCS_TEAR_MODE_VBLANK);
	if (ret < 0) {
		dev_err(dev, "Failed to set tear on: %d\n", ret);
		return ret;
	}

	/* DSC Setting */
	mipi_dsi_dcs_write_seq(dsi, 0x9d, 0x01);
	mipi_dsi_dcs_write_seq(dsi, 0x9e,
		0x11, 0x00, 0x00, 0x89, 0x30, 0x80, 0x09, 0x60,
		0x04, 0x38, 0x00, 0x08, 0x02, 0x1c, 0x02, 0x1c,
		0x02, 0x00, 0x02, 0x0e, 0x00, 0x20, 0x00, 0xbb,
		0x00, 0x07, 0x00, 0x0c, 0x0d, 0xb7, 0x0c, 0xb7,
		0x18, 0x00, 0x10, 0xf0, 0x03, 0x0c, 0x20, 0x00,
		0x06, 0x0b, 0x0b, 0x33, 0x0e, 0x1c, 0x2a, 0x38,
		0x46, 0x54, 0x62, 0x69, 0x70, 0x77, 0x79, 0x7b,
		0x7d, 0x7e, 0x01, 0x02, 0x01, 0x00, 0x09, 0x40,
		0x09, 0xbe, 0x19, 0xfc, 0x19, 0xfa, 0x19, 0xf8,
		0x1a, 0x38, 0x1a, 0x78, 0x1a, 0xb6, 0x2a, 0xf6,
		0x2b, 0x34, 0x2b, 0x74, 0x3b, 0x74, 0x6b, 0xf4,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);

	/* 3.2 CASET / PASET (1080 x 2400) */
	ret = mipi_dsi_dcs_set_column_address(dsi, 0x0000, 0x0437);
	if (ret < 0)
		return ret;
	ret = mipi_dsi_dcs_set_page_address(dsi, 0x0000, 0x095f);
	if (ret < 0)
		return ret;

	/* 3.3 11-Bit Dimming */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq(dsi, 0xb7, 0x4f);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* 3.4 Err FG Setting */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x02);
	mipi_dsi_dcs_write_seq(dsi, 0xec, 0x00, 0xc0, 0xc3, 0x43);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x0d);
	mipi_dsi_dcs_write_seq(dsi, 0xec, 0x19);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x06);
	mipi_dsi_dcs_write_seq(dsi, 0xe4, 0xd0);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* 3.5 Ripple improvement */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x36);
	mipi_dsi_dcs_write_seq(dsi, 0xd3, 0x0f);
	mipi_dsi_dcs_write_seq(dsi, 0xf7, 0x03);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* 3.6 OFC (MIPI 1100 Mbps/Lane, OSC 108.5 MHz) */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq(dsi, 0xe4, 0xa6, 0x75, 0xa3);
	mipi_dsi_dcs_write_seq(dsi, 0xe9,
		0x11, 0x75, 0xa6, 0x75, 0xa3, 0x8d, 0x06,
		0x20, 0x8c, 0xa2, 0x4e, 0x00, 0x32, 0x32);
	mipi_dsi_dcs_write_seq(dsi, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* TSP vsync / hsync */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xdf, 0x83, 0x00, 0x10);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x01);
	mipi_dsi_dcs_write_seq(dsi, 0xe6, 0x01);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* Flicker */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x08);
	mipi_dsi_dcs_write_seq(dsi, 0xd4, 0x05);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);

	/* 3.7 Hporch setting + 90ms settle */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xfc, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x16);
	mipi_dsi_dcs_write_seq(dsi, 0xd1, 0x2e);
	mipi_dsi_dcs_write_seq(dsi, 0xfc, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);
	msleep(90);

	/* Dimming setting (l11r: 0x10 = 16 frames, 0x93 = ELVSS DIM ON) */
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0x5a, 0x5a);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x06);
	mipi_dsi_dcs_write_seq(dsi, 0xb7, 0x10);
	mipi_dsi_dcs_write_seq(dsi, 0xb0, 0x05);
	mipi_dsi_dcs_write_seq(dsi, 0xb7, 0x93);
	mipi_dsi_dcs_write_seq(dsi, 0xf0, 0xa5, 0xa5);
	mipi_dsi_dcs_write_seq(dsi, MIPI_DCS_WRITE_CONTROL_DISPLAY, 0x20);

	/* Refresh rate select: 0x10 = 120Hz, 0x00 = 60Hz */
	if (vrefresh >= 90)
		mipi_dsi_dcs_write_seq(dsi, 0x60, 0x10);
	else
		mipi_dsi_dcs_write_seq(dsi, 0x60, 0x00);

	return 0;
}

static int samsung_l11r_prepare(struct drm_panel *panel)
{
	struct samsung_l11r *ctx = to_samsung_l11r(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	struct drm_dsc_picture_parameter_set pps;
	int ret;

	if (ctx->prepared)
		return 0;

	ret = regulator_bulk_enable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret < 0) {
		dev_err(dev, "Failed to enable regulators: %d\n", ret);
		return ret;
	}

	samsung_l11r_reset(ctx);

	ret = samsung_l11r_on(ctx);
	if (ret < 0) {
		dev_err(dev, "Failed to initialize l11r panel: %d\n", ret);
		gpiod_set_value_cansleep(ctx->reset_gpio, 1);
		regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
		return ret;
	}

	drm_dsc_pps_payload_pack(&pps, dsi->dsc);
	ret = mipi_dsi_picture_parameter_set(dsi, &pps);
	if (ret < 0) {
		dev_err(dev, "Failed to transmit DSC PPS: %d\n", ret);
		goto err_unprepare;
	}

	ret = mipi_dsi_compression_mode(dsi, true);
	if (ret < 0) {
		dev_err(dev, "Failed to enable DSC compression mode: %d\n", ret);
		goto err_unprepare;
	}

	msleep(28);
	ctx->prepared = true;
	return 0;

err_unprepare:
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	return ret;
}

/*
 * The stock l11r sequence enables BCTRL + DD 120 ms after first light.
 * Keep brightness and display-control transactions in the same HS mode.
 */
static void samsung_l11r_dimming_work(struct work_struct *work)
{
	struct samsung_l11r *ctx = container_of(to_delayed_work(work),
					      struct samsung_l11r, dimming_work);
	struct mipi_dsi_device *dsi = ctx->dsi;
	const u8 control = 0x28;
	unsigned long flags;
	ssize_t ret;

	mutex_lock(&ctx->bl_lock);
	if (ctx->enabled && ctx->lit) {
		flags = dsi->mode_flags;
		dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
		ret = mipi_dsi_dcs_write(dsi, MIPI_DCS_WRITE_CONTROL_DISPLAY,
					 &control, sizeof(control));
		dsi->mode_flags = flags;
		if (ret < 0)
			dev_warn_ratelimited(&dsi->dev, "Dimming failed: %zd\n", ret);
		else if (IS_ENABLED(CONFIG_MUNCH_ANDROID_TRIAL))
			dev_info(&dsi->dev, "l11r panel dimming enabled\n");
	}
	mutex_unlock(&ctx->bl_lock);
}

static void samsung_l11r_stop_backlight(struct samsung_l11r *ctx)
{
	mutex_lock(&ctx->bl_lock);
	ctx->enabled = false;
	ctx->lit = false;
	mutex_unlock(&ctx->bl_lock);
	cancel_delayed_work_sync(&ctx->dimming_work);
}

static int samsung_l11r_enable(struct drm_panel *panel)
{
	struct samsung_l11r *ctx = to_samsung_l11r(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	struct drm_dsc_picture_parameter_set pps;
	u16 br = 1023;
	int ret;

	if (ctx->enabled)
		return 0;

	ret = mipi_dsi_dcs_set_display_on(dsi);
	if (ret < 0) {
		dev_err(dev, "Failed to set display on: %d\n", ret);
		return ret;
	}
	usleep_range(10000, 11000);

	drm_dsc_pps_payload_pack(&pps, dsi->dsc);
	ret = mipi_dsi_picture_parameter_set(dsi, &pps);
	if (ret < 0) {
		dev_err(dev, "Failed to re-transmit PPS: %d\n", ret);
		return ret;
	}
	msleep(28);

	if (panel->backlight && panel->backlight->props.brightness > 0)
		br = panel->backlight->props.brightness;

	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_set_display_brightness_large(dsi, br);
	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	if (ret < 0)
		dev_warn(dev, "Failed to set initial brightness %u: %d\n", br, ret);

	mutex_lock(&ctx->bl_lock);
	ctx->enabled = true;
	ctx->next_bl_report = jiffies;
	mutex_unlock(&ctx->bl_lock);
	return 0;
}

static int samsung_l11r_disable(struct drm_panel *panel)
{
	struct samsung_l11r *ctx = to_samsung_l11r(panel);
	struct mipi_dsi_device *dsi = ctx->dsi;
	struct device *dev = &dsi->dev;
	int ret;

	if (!ctx->enabled)
		return 0;

	samsung_l11r_stop_backlight(ctx);

	dsi->mode_flags |= MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_set_display_off(dsi);
	if (ret < 0)
		dev_err(dev, "Failed to set display off: %d\n", ret);
	msleep(20);

	mipi_dsi_dcs_write_seq(dsi, MIPI_DCS_WRITE_CONTROL_DISPLAY, 0x20);

	ret = mipi_dsi_dcs_enter_sleep_mode(dsi);
	if (ret < 0)
		dev_err(dev, "Failed to enter sleep mode: %d\n", ret);
	msleep(120);

	return ret;
}

static int samsung_l11r_unprepare(struct drm_panel *panel)
{
	struct samsung_l11r *ctx = to_samsung_l11r(panel);

	if (!ctx->prepared)
		return 0;

	samsung_l11r_stop_backlight(ctx);
	gpiod_set_value_cansleep(ctx->reset_gpio, 1);
	msleep(10);
	regulator_bulk_disable(ARRAY_SIZE(ctx->supplies), ctx->supplies);
	ctx->prepared = false;

	return 0;
}

static int samsung_l11r_get_modes(struct drm_panel *panel,
				  struct drm_connector *connector)
{
	struct samsung_l11r *ctx = to_samsung_l11r(panel);
	struct drm_display_mode *mode;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(samsung_l11r_modes); i++) {
		mode = drm_mode_duplicate(connector->dev, &samsung_l11r_modes[i]);
		if (!mode)
			return -ENOMEM;

		drm_mode_set_name(mode);
		drm_mode_probed_add(connector, mode);
	}

	connector->display_info.width_mm = 70;
	connector->display_info.height_mm = 155;
	connector->display_info.bpc = 8;
	ctx->connector = connector;

	return ARRAY_SIZE(samsung_l11r_modes);
}

static enum drm_panel_orientation
samsung_l11r_get_orientation(struct drm_panel *panel)
{
	return to_samsung_l11r(panel)->orientation;
}

static const struct drm_panel_funcs samsung_l11r_funcs = {
	.prepare = samsung_l11r_prepare,
	.enable = samsung_l11r_enable,
	.disable = samsung_l11r_disable,
	.unprepare = samsung_l11r_unprepare,
	.get_modes = samsung_l11r_get_modes,
	.get_orientation = samsung_l11r_get_orientation,
};

static int samsung_l11r_bl_update_status(struct backlight_device *bl)
{
	struct samsung_l11r *ctx = bl_get_data(bl);
	struct mipi_dsi_device *dsi = ctx->dsi;
	u16 brightness = backlight_get_brightness(bl);
	unsigned long flags;
	int ret = 0;

	/* Drain a pending first-light transition before starting a new one. */
	if (!brightness)
		cancel_delayed_work_sync(&ctx->dimming_work);

	mutex_lock(&ctx->bl_lock);
	if (!ctx->enabled)
		goto out;
	flags = dsi->mode_flags;
	dsi->mode_flags &= ~MIPI_DSI_MODE_LPM;
	ret = mipi_dsi_dcs_set_display_brightness_large(dsi, brightness);
	dsi->mode_flags = flags;
	if (ret) {
		dev_warn_ratelimited(&dsi->dev, "l11r brightness write failed: %d\n", ret);
		goto out;
	}
	if (IS_ENABLED(CONFIG_MUNCH_ANDROID_TRIAL) &&
	    time_after_eq(jiffies, ctx->next_bl_report)) {
		ctx->next_bl_report = jiffies + HZ;
		dev_info(&dsi->dev, "l11r brightness %u\n", brightness);
	}
	if (brightness && !ctx->lit)
		mod_delayed_work(system_wq, &ctx->dimming_work, msecs_to_jiffies(120));
	ctx->lit = brightness != 0;
out:
	mutex_unlock(&ctx->bl_lock);
	return ret;
}

static const struct backlight_ops samsung_l11r_bl_ops = {
	.update_status = samsung_l11r_bl_update_status,
};

static struct backlight_device *
samsung_l11r_create_backlight(struct samsung_l11r *ctx)
{
	struct device *dev = &ctx->dsi->dev;
	const struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.brightness = 1023,
		.max_brightness = 2047,
	};

	return devm_backlight_device_register(dev, dev_name(dev), dev, ctx,
					      &samsung_l11r_bl_ops, &props);
}

static int samsung_l11r_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct samsung_l11r *ctx;
	struct drm_dsc_config *dsc;
	int ret;

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	dsc = devm_kzalloc(dev, sizeof(*dsc), GFP_KERNEL);
	if (!dsc)
		return -ENOMEM;

	/* VESA DSC 1.1: 1080x2400, 2 slices/line (540x8), 8 bpc -> 8 bpp */
	dsc->dsc_version_major = 1;
	dsc->dsc_version_minor = 1;
	dsc->slice_width = 540;
	dsc->slice_height = 8;
	dsc->slice_count = 2;
	dsc->bits_per_component = 8;
	dsc->bits_per_pixel = 8 << 4;
	dsc->block_pred_enable = true;

	ctx->supplies[0].supply = "vddio";
	ctx->supplies[1].supply = "vci";
	ctx->supplies[2].supply = "dvdd";
	ret = devm_regulator_bulk_get(dev, ARRAY_SIZE(ctx->supplies), ctx->supplies);
	if (ret < 0)
		return dev_err_probe(dev, ret, "Failed to get panel supplies\n");

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(ctx->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(ctx->reset_gpio),
				     "Failed to get reset-gpios\n");

	ret = of_drm_get_panel_orientation(dev->of_node, &ctx->orientation);
	if (ret < 0)
		ctx->orientation = DRM_MODE_PANEL_ORIENTATION_NORMAL;

	ctx->dsi = dsi;
	mipi_dsi_set_drvdata(dsi, ctx);

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_CLOCK_NON_CONTINUOUS | MIPI_DSI_MODE_LPM;
	dsi->dsc = dsc;

	drm_panel_init(&ctx->panel, dev, &samsung_l11r_funcs,
		       DRM_MODE_CONNECTOR_DSI);
	ctx->panel.prepare_prev_first = true;

	mutex_init(&ctx->bl_lock);
	INIT_DELAYED_WORK(&ctx->dimming_work, samsung_l11r_dimming_work);
	ctx->panel.backlight = samsung_l11r_create_backlight(ctx);
	if (IS_ERR(ctx->panel.backlight))
		return dev_err_probe(dev, PTR_ERR(ctx->panel.backlight),
				     "Failed to create backlight\n");

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0) {
		drm_panel_remove(&ctx->panel);
		return dev_err_probe(dev, ret, "Failed to attach to DSI host\n");
	}

	dev_info(dev, "Samsung l11r 1080x2400 120Hz DSC OLED panel probed\n");
	return 0;
}

static void samsung_l11r_remove(struct mipi_dsi_device *dsi)
{
	struct samsung_l11r *ctx = mipi_dsi_get_drvdata(dsi);
	int ret;

	samsung_l11r_stop_backlight(ctx);
	ret = mipi_dsi_detach(dsi);
	if (ret < 0)
		dev_err(&dsi->dev, "Failed to detach from DSI host: %d\n", ret);

	drm_panel_remove(&ctx->panel);
}

static const struct of_device_id samsung_l11r_of_match[] = {
	{ .compatible = "xiaomi,munch-l11r-38-08-0a" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, samsung_l11r_of_match);

static struct mipi_dsi_driver samsung_l11r_driver = {
	.probe = samsung_l11r_probe,
	.remove = samsung_l11r_remove,
	.driver = {
		.name = "panel-samsung-l11r",
		.of_match_table = samsung_l11r_of_match,
	},
};
module_mipi_dsi_driver(samsung_l11r_driver);

MODULE_DESCRIPTION("Samsung E4 l11r 1080x2400 120Hz DSC OLED panel driver for Xiaomi POCO F4 (munch)");
MODULE_LICENSE("GPL");
