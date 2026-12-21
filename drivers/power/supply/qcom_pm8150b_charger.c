// SPDX-License-Identifier: GPL-2.0-only
/*
 * PM8150B SMB5 low-power USB charger monitoring.
 * Register map and units from the downstream smb5-reg.h and
 * smb5_pm8150b_params. Leave charger enable, APSD, JEITA and AICL to HW.
 */
#include <linux/bitfield.h>
#include <linux/iio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>
#include <soc/qcom/qcom-spmi-pmic.h>

#define CHGR_BASE		0x1000
#define CHGR_STATUS		0x06
#define CHGR_STATE		GENMASK(2, 0)
#define CHGR_TEMP		0x0d
#define TEMP_HOT		BIT(3)
#define TEMP_COLD		BIT(2)
#define TEMP_WARM		BIT(5)
#define TEMP_COOL		BIT(4)
#define CHGR_FCC		0x61
#define CHGR_FV			0x70
#define CHGR_JEITA_EN		0x90
#define DCDC_AICL_STATUS	0x108
#define DCDC_POWER_PATH		0x10b
#define USB_ACTIVE		(BIT(4) | BIT(0))
#define USBIN_RT_STATUS		0x310
#define USBIN_PRESENT		BIT(4)
#define USBIN_ICL		0x370

#define FV_BASE_UV		3600000
#define FV_STEP_UV		10000
#define FV_MAX_UV		4450000
#define CURRENT_STEP_UA		50000
#define CURRENT_MAX_UA		3000000
#define SMB5_POLL_INTERVAL_MS	1000

struct smb5 {
	struct regmap *map;
	struct iio_channel *vbus;
	struct power_supply *psy;
	struct delayed_work poll_work;
	int last_present;
	int last_online;
	int last_status;
};

static enum power_supply_property smb5_props[] = {
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
	POWER_SUPPLY_PROP_CURRENT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
};

static int smb5_get_property(struct power_supply *psy,
			     enum power_supply_property prop,
			     union power_supply_propval *val)
{
	struct smb5 *chip = power_supply_get_drvdata(psy);
	unsigned int reg, raw;
	int ret;

	switch (prop) {
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		return iio_read_channel_processed(chip->vbus, &val->intval);
	case POWER_SUPPLY_PROP_PRESENT:
		reg = USBIN_RT_STATUS;
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		reg = DCDC_POWER_PATH;
		break;
	case POWER_SUPPLY_PROP_STATUS:
		reg = CHGR_STATUS;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		reg = CHGR_TEMP;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		reg = USBIN_ICL;
		break;
	case POWER_SUPPLY_PROP_CURRENT_MAX:
		reg = DCDC_AICL_STATUS;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		reg = CHGR_FCC;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		reg = CHGR_FV;
		break;
	default:
		return -EINVAL;
	}

	ret = regmap_read(chip->map, CHGR_BASE + reg, &raw);
	if (ret)
		return ret;

	switch (reg) {
	case USBIN_RT_STATUS:
		val->intval = !!(raw & USBIN_PRESENT);
		break;
	case DCDC_POWER_PATH:
		val->intval = (raw & USB_ACTIVE) == USB_ACTIVE;
		break;
	case CHGR_STATUS:
		switch (FIELD_GET(CHGR_STATE, raw)) {
		case 1 ... 4: /* trickle, precharge, full-on, taper */
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
			break;
		case 5: /* terminated */
			val->intval = POWER_SUPPLY_STATUS_FULL;
			break;
		default:
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
		}
		break;
	case CHGR_TEMP:
		if (raw & TEMP_HOT)
			val->intval = POWER_SUPPLY_HEALTH_OVERHEAT;
		else if (raw & TEMP_COLD)
			val->intval = POWER_SUPPLY_HEALTH_COLD;
		else if (raw & TEMP_WARM)
			val->intval = POWER_SUPPLY_HEALTH_WARM;
		else if (raw & TEMP_COOL)
			val->intval = POWER_SUPPLY_HEALTH_COOL;
		else
			val->intval = POWER_SUPPLY_HEALTH_GOOD;
		break;
	case CHGR_FV:
		val->intval = FV_BASE_UV + raw * FV_STEP_UV;
		break;
	default:
		val->intval = raw * CURRENT_STEP_UA;
	}
	return 0;
}

static const struct power_supply_desc smb5_desc = {
	.name = "pm8150b-usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = smb5_props,
	.num_properties = ARRAY_SIZE(smb5_props),
	.get_property = smb5_get_property,
};

/* Never raise a firmware limit, even when it is zero. Verify each change. */
static int smb5_cap(struct device *dev, struct regmap *map, unsigned int reg,
		    unsigned int ceiling)
{
	unsigned int prev, actual;
	int ret;

	ret = regmap_read(map, CHGR_BASE + reg, &prev);
	if (ret)
		return ret;
	if (prev > ceiling) {
		ret = regmap_write(map, CHGR_BASE + reg, ceiling);
		if (ret)
			return ret;
	}
	ret = regmap_read(map, CHGR_BASE + reg, &actual);
	if (ret)
		return ret;
	dev_info(dev, "limit %#x firmware %u readback %u\n",
		 CHGR_BASE + reg, prev, actual);
	return actual > min(prev, ceiling) ? -EIO : 0;
}

static void smb5_poll_work(struct work_struct *work)
{
	struct smb5 *chip = container_of(work, struct smb5, poll_work.work);
	unsigned int present_raw, path_raw, status_raw;
	int present, online, status;

	if (!regmap_read(chip->map, CHGR_BASE + USBIN_RT_STATUS, &present_raw) &&
	    !regmap_read(chip->map, CHGR_BASE + DCDC_POWER_PATH, &path_raw) &&
	    !regmap_read(chip->map, CHGR_BASE + CHGR_STATUS, &status_raw)) {
		present = !!(present_raw & USBIN_PRESENT);
		online = (path_raw & USB_ACTIVE) == USB_ACTIVE;
		status = FIELD_GET(CHGR_STATE, status_raw);

		if (present != chip->last_present ||
		    online != chip->last_online ||
		    status != chip->last_status) {
			chip->last_present = present;
			chip->last_online = online;
			chip->last_status = status;
			power_supply_changed(chip->psy);
		}
	}

	schedule_delayed_work(&chip->poll_work,
			      msecs_to_jiffies(SMB5_POLL_INTERVAL_MS));
}

static void smb5_cancel_poll(void *data)
{
	struct smb5 *chip = data;

	cancel_delayed_work_sync(&chip->poll_work);
}

static int smb5_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct power_supply_config cfg = { .of_node = dev->of_node };
	const struct qcom_spmi_pmic *pmic;
	struct device_node *battery;
	struct power_supply *psy;
	struct smb5 *chip;
	u32 base, fv, fcc, icl, jeita;
	int ret;

	pmic = qcom_pmic_get(dev);
	if (IS_ERR(pmic))
		return PTR_ERR(pmic);
	if (pmic->subtype != PM8150B_SUBTYPE ||
	    of_property_read_u32(dev->of_node, "reg", &base) || base != CHGR_BASE)
		return -ENODEV;

	battery = of_parse_phandle(dev->of_node, "monitored-battery", 0);
	if (!battery)
		return -EINVAL;
	ret = of_property_read_u32(battery, "constant-charge-voltage-max-microvolt", &fv);
	if (!ret)
		ret = of_property_read_u32(battery, "constant-charge-current-max-microamp", &fcc);
	of_node_put(battery);
	if (ret || of_property_read_u32(dev->of_node, "input-current-limit-microamp", &icl) ||
	    fv < FV_BASE_UV || fv > FV_MAX_UV || fcc < CURRENT_STEP_UA ||
	    fcc > CURRENT_MAX_UA || icl < CURRENT_STEP_UA || icl > CURRENT_MAX_UA)
		return dev_err_probe(dev, -EINVAL, "invalid low-power limits\n");

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;
	chip->map = dev_get_regmap(dev->parent, NULL);
	if (!chip->map)
		return -ENODEV;

	ret = smb5_cap(dev, chip->map, CHGR_FV, (fv - FV_BASE_UV) / FV_STEP_UV);
	if (!ret)
		ret = smb5_cap(dev, chip->map, CHGR_FCC, fcc / CURRENT_STEP_UA);
	if (!ret)
		ret = smb5_cap(dev, chip->map, USBIN_ICL, icl / CURRENT_STEP_UA);
	if (ret)
		return dev_err_probe(dev, ret, "cannot verify charge limits\n");

	if (!regmap_read(chip->map, CHGR_BASE + CHGR_JEITA_EN, &jeita))
		dev_info(dev, "firmware JEITA compensation mask %#x\n", jeita & 0xf);

	chip->vbus = devm_iio_channel_get(dev, "usbin_v");
	if (IS_ERR(chip->vbus))
		return dev_err_probe(dev, PTR_ERR(chip->vbus), "no VBUS ADC\n");

	cfg.drv_data = chip;
	psy = devm_power_supply_register(dev, &smb5_desc, &cfg);
	if (IS_ERR(psy))
		return PTR_ERR(psy);

	chip->psy = psy;
	chip->last_present = -1;
	chip->last_online = -1;
	chip->last_status = -1;
	INIT_DELAYED_WORK(&chip->poll_work, smb5_poll_work);
	ret = devm_add_action_or_reset(dev, smb5_cancel_poll, chip);
	if (ret)
		return ret;
	platform_set_drvdata(pdev, chip);
	schedule_delayed_work(&chip->poll_work,
			      msecs_to_jiffies(SMB5_POLL_INTERVAL_MS));
	return 0;
}

static int __maybe_unused smb5_resume(struct device *dev)
{
	struct smb5 *chip = dev_get_drvdata(dev);

	if (chip && chip->psy)
		mod_delayed_work(system_wq, &chip->poll_work, 0);
	return 0;
}

static SIMPLE_DEV_PM_OPS(smb5_pm_ops, NULL, smb5_resume);

static const struct of_device_id smb5_match[] = {
	{ .compatible = "qcom,pm8150b-charger" },
	{}
};
MODULE_DEVICE_TABLE(of, smb5_match);

static struct platform_driver smb5_driver = {
	.probe = smb5_probe,
	.driver = {
		.name = "qcom-pm8150b-charger",
		.of_match_table = smb5_match,
		.pm = &smb5_pm_ops,
	},
};
module_platform_driver(smb5_driver);

MODULE_DESCRIPTION("Qualcomm PM8150B low-power USB charger");
MODULE_LICENSE("GPL");
