/*
 * Copyright (c) 2026 Aditya Raj
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define DT_DRV_COMPAT zephyr_fake_haptics

#include <zephyr/device.h>
#include <zephyr/drivers/haptics.h>
#include "fake_haptics.h"

static int fake_haptics_start_output(const struct device *dev)
{
	struct fake_haptics_data *data = dev->data;

	data->start_count++;
	data->running = true;

	return 0;
}

static int fake_haptics_stop_output(const struct device *dev)
{
	struct fake_haptics_data *data = dev->data;

	data->stop_count++;
	data->running = false;

	return 0;
}

static int fake_haptics_select_source(const struct device *dev, const enum haptics_source src,
				      const union haptics_config *const cfg)
{
	ARG_UNUSED(dev);
	ARG_UNUSED(src);
	ARG_UNUSED(cfg);

	return 0;
}

static DEVICE_API(haptics, fake_haptics_api) = {
	.start_output = fake_haptics_start_output,
	.stop_output = fake_haptics_stop_output,
	.select_source = fake_haptics_select_source,
};

#define FAKE_HAPTICS_DEFINE(inst)                                                                  \
	static struct fake_haptics_data fake_haptics_data_##inst;                                  \
	DEVICE_DT_INST_DEFINE(inst, NULL, NULL, &fake_haptics_data_##inst, NULL, POST_KERNEL,      \
			      CONFIG_KERNEL_INIT_PRIORITY_DEVICE, &fake_haptics_api);

DT_INST_FOREACH_STATUS_OKAY(FAKE_HAPTICS_DEFINE)
