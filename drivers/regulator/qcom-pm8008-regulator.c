// SPDX-License-Identifier: GPL-2.0-only
/*
 * Qualcomm PM8008 camera PMIC regulator driver
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/of_regulator.h>

#define MISC_CHIP_ENABLE_REG		0x0950
#define CHIP_ENABLE_BIT			BIT(0)

#define LDO_STATUS1_REG(base)		((base) + 0x08)
#define VREG_READY_BIT			BIT(7)

#define LDO_VSET_LB_REG(base)		((base) + 0x40)

#define LDO_MODE_CTL1_REG(base)		((base) + 0x45)
#define MODE_PRIMARY_MASK		GENMASK(2, 0)
#define LDO_MODE_NPM			7

#define LDO_ENABLE_REG(base)		((base) + 0x46)
#define ENABLE_BIT			BIT(7)

#define VSET_STEP_UV			8000
#define PM8008_NUM_LDOS			7

static DEFINE_MUTEX(pm8008_chip_lock);
static struct regmap *pm8008_chip_regmap;
static unsigned int pm8008_chip_en_count;

struct pm8008_ldo_data {
	const char *name;
	const char *supply_name;
	u16 base;
	unsigned int min_uv;
	unsigned int max_uv;
};

struct pm8008_ldo {
	struct device *dev;
	struct regmap *regmap;
	struct regulator_desc rdesc;
	u16 base;
};

static const struct pm8008_ldo_data pm8008_ldos[PM8008_NUM_LDOS] = {
	{ "ldo1", "vdd-l1-l2", 0x4000,  528000, 1504000 },
	{ "ldo2", "vdd-l1-l2", 0x4100,  528000, 1504000 },
	{ "ldo3", "vdd-l3-l4", 0x4200, 1504000, 3400000 },
	{ "ldo4", "vdd-l3-l4", 0x4300, 1504000, 3400000 },
	{ "ldo5", "vdd-l5",    0x4400, 1504000, 3400000 },
	{ "ldo6", "vdd-l6",    0x4500, 1504000, 3400000 },
	{ "ldo7", "vdd-l7",    0x4600, 1504000, 3400000 },
};

static int pm8008_chip_enable_get(void)
{
	int ret = 0;

	mutex_lock(&pm8008_chip_lock);
	if (!pm8008_chip_regmap) {
		mutex_unlock(&pm8008_chip_lock);
		return -ENODEV;
	}
	if (pm8008_chip_en_count == 0) {
		ret = regmap_update_bits(pm8008_chip_regmap,
					 MISC_CHIP_ENABLE_REG,
					 CHIP_ENABLE_BIT, CHIP_ENABLE_BIT);
	}
	if (!ret)
		pm8008_chip_en_count++;
	mutex_unlock(&pm8008_chip_lock);

	return ret;
}

static int pm8008_chip_enable_put(void)
{
	int ret = 0;

	mutex_lock(&pm8008_chip_lock);
	if (!pm8008_chip_regmap) {
		mutex_unlock(&pm8008_chip_lock);
		return -ENODEV;
	}
	if (pm8008_chip_en_count > 0) {
		pm8008_chip_en_count--;
		if (pm8008_chip_en_count == 0) {
			ret = regmap_update_bits(pm8008_chip_regmap,
						 MISC_CHIP_ENABLE_REG,
						 CHIP_ENABLE_BIT, 0);
		}
	}
	mutex_unlock(&pm8008_chip_lock);

	return ret;
}

static int pm8008_chip_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regmap *regmap;

	regmap = dev_get_regmap(dev->parent, NULL);
	if (!regmap)
		return -ENODEV;

	mutex_lock(&pm8008_chip_lock);
	pm8008_chip_regmap = regmap;
	pm8008_chip_en_count = 0;
	mutex_unlock(&pm8008_chip_lock);

	dev_info(dev, "PM8008 chip enable interface ready\n");
	return 0;
}

static int pm8008_chip_remove(struct platform_device *pdev)
{
	mutex_lock(&pm8008_chip_lock);
	pm8008_chip_regmap = NULL;
	pm8008_chip_en_count = 0;
	mutex_unlock(&pm8008_chip_lock);
	return 0;
}

static const struct of_device_id pm8008_chip_match[] = {
	{ .compatible = "qcom,pm8008-chip" },
	{ }
};
MODULE_DEVICE_TABLE(of, pm8008_chip_match);

static struct platform_driver pm8008_chip_driver = {
	.driver = {
		.name = "qcom-pm8008-chip",
		.of_match_table = pm8008_chip_match,
	},
	.probe = pm8008_chip_probe,
	.remove = pm8008_chip_remove,
};

static int pm8008_ldo_get_voltage_sel(struct regulator_dev *rdev)
{
	struct pm8008_ldo *ldo = rdev_get_drvdata(rdev);
	u8 vset[2];
	unsigned int uv;
	int ret;

	ret = regmap_bulk_read(ldo->regmap, LDO_VSET_LB_REG(ldo->base),
			       vset, sizeof(vset));
	if (ret < 0)
		return ret;

	uv = ((unsigned int)vset[1] << 8 | vset[0]) * 1000;
	if (uv < ldo->rdesc.min_uV)
		return 0;

	return (uv - ldo->rdesc.min_uV) / ldo->rdesc.uV_step;
}

static int pm8008_ldo_set_voltage_sel(struct regulator_dev *rdev,
				      unsigned int selector)
{
	struct pm8008_ldo *ldo = rdev_get_drvdata(rdev);
	unsigned int mv;
	u8 vset[2];

	mv = (ldo->rdesc.min_uV + selector * ldo->rdesc.uV_step) / 1000;
	vset[0] = mv & 0xff;
	vset[1] = (mv >> 8) & 0xff;

	return regmap_bulk_write(ldo->regmap, LDO_VSET_LB_REG(ldo->base),
				 vset, sizeof(vset));
}

static int pm8008_ldo_is_enabled(struct regulator_dev *rdev)
{
	struct pm8008_ldo *ldo = rdev_get_drvdata(rdev);
	unsigned int val;
	int ret;

	ret = regmap_read(ldo->regmap, LDO_ENABLE_REG(ldo->base), &val);
	if (ret < 0)
		return ret;

	return !!(val & ENABLE_BIT);
}

static int pm8008_ldo_enable(struct regulator_dev *rdev)
{
	struct pm8008_ldo *ldo = rdev_get_drvdata(rdev);
	unsigned int status = 0;
	int ret, tries;

	ret = pm8008_chip_enable_get();
	if (ret < 0)
		return ret;

	ret = regmap_update_bits(ldo->regmap, LDO_MODE_CTL1_REG(ldo->base),
				 MODE_PRIMARY_MASK, LDO_MODE_NPM);
	if (ret < 0)
		goto err_disable_en;

	ret = regmap_update_bits(ldo->regmap, LDO_ENABLE_REG(ldo->base),
				 ENABLE_BIT, ENABLE_BIT);
	if (ret < 0)
		goto err_disable_en;

	for (tries = 0; tries < 20; tries++) {
		usleep_range(500, 1000);
		ret = regmap_read(ldo->regmap, LDO_STATUS1_REG(ldo->base),
				  &status);
		if (ret < 0)
			goto err_disable_ldo;
		if (status & VREG_READY_BIT)
			return 0;
	}

	dev_err(ldo->dev, "%s: timed out waiting for VREG_READY (status=0x%02x)\n",
		ldo->rdesc.name, status);
	ret = -ETIMEDOUT;

err_disable_ldo:
	regmap_update_bits(ldo->regmap, LDO_ENABLE_REG(ldo->base),
			   ENABLE_BIT, 0);
err_disable_en:
	pm8008_chip_enable_put();
	return ret;
}

static int pm8008_ldo_disable(struct regulator_dev *rdev)
{
	struct pm8008_ldo *ldo = rdev_get_drvdata(rdev);
	int ret;

	ret = regmap_update_bits(ldo->regmap, LDO_ENABLE_REG(ldo->base),
				 ENABLE_BIT, 0);
	if (ret < 0)
		return ret;

	return pm8008_chip_enable_put();
}

static const struct regulator_ops pm8008_ldo_ops = {
	.enable = pm8008_ldo_enable,
	.disable = pm8008_ldo_disable,
	.is_enabled = pm8008_ldo_is_enabled,
	.list_voltage = regulator_list_voltage_linear,
	.set_voltage_sel = pm8008_ldo_set_voltage_sel,
	.get_voltage_sel = pm8008_ldo_get_voltage_sel,
};

static int pm8008_regulator_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct regmap *regmap;
	bool ready;
	int i;

	regmap = dev_get_regmap(dev->parent, NULL);
	if (!regmap)
		return -ENODEV;

	mutex_lock(&pm8008_chip_lock);
	ready = (pm8008_chip_regmap != NULL);
	mutex_unlock(&pm8008_chip_lock);
	if (!ready)
		return -EPROBE_DEFER;

	for (i = 0; i < PM8008_NUM_LDOS; i++) {
		const struct pm8008_ldo_data *data = &pm8008_ldos[i];
		struct pm8008_ldo *ldo;
		struct regulator_config cfg = {};
		struct regulator_dev *rdev;

		ldo = devm_kzalloc(dev, sizeof(*ldo), GFP_KERNEL);
		if (!ldo)
			return -ENOMEM;

		ldo->dev = dev;
		ldo->regmap = regmap;
		ldo->base = data->base;

		ldo->rdesc.name = data->name;
		ldo->rdesc.of_match = data->name;
		ldo->rdesc.supply_name = data->supply_name;
		ldo->rdesc.type = REGULATOR_VOLTAGE;
		ldo->rdesc.ops = &pm8008_ldo_ops;
		ldo->rdesc.owner = THIS_MODULE;
		ldo->rdesc.min_uV = data->min_uv;
		ldo->rdesc.uV_step = VSET_STEP_UV;
		ldo->rdesc.n_voltages =
			(data->max_uv - data->min_uv) / VSET_STEP_UV + 1;

		cfg.dev = dev;
		cfg.driver_data = ldo;

		rdev = devm_regulator_register(dev, &ldo->rdesc, &cfg);
		if (IS_ERR(rdev))
			return dev_err_probe(dev, PTR_ERR(rdev),
					     "failed to register %s\n",
					     data->name);
	}

	dev_info(dev, "registered %d PM8008 LDO regulators\n", PM8008_NUM_LDOS);
	return 0;
}

static const struct of_device_id pm8008_regulator_match[] = {
	{ .compatible = "qcom,pm8008-regulator" },
	{ }
};
MODULE_DEVICE_TABLE(of, pm8008_regulator_match);

static struct platform_driver pm8008_regulator_driver = {
	.driver = {
		.name = "qcom-pm8008-regulator",
		.of_match_table = pm8008_regulator_match,
	},
	.probe = pm8008_regulator_probe,
};

static int __init pm8008_regulator_init(void)
{
	int ret;

	ret = platform_driver_register(&pm8008_chip_driver);
	if (ret)
		return ret;

	ret = platform_driver_register(&pm8008_regulator_driver);
	if (ret) {
		platform_driver_unregister(&pm8008_chip_driver);
		return ret;
	}

	return 0;
}
module_init(pm8008_regulator_init);

static void __exit pm8008_regulator_exit(void)
{
	platform_driver_unregister(&pm8008_regulator_driver);
	platform_driver_unregister(&pm8008_chip_driver);
}
module_exit(pm8008_regulator_exit);

MODULE_DESCRIPTION("Qualcomm PM8008 camera PMIC regulator driver");
MODULE_LICENSE("GPL");
