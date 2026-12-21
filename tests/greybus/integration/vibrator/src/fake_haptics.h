/*
 * Copyright (c) 2026 Aditya Raj
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef FAKE_HAPTICS_H_
#define FAKE_HAPTICS_H_

#include <stdbool.h>
#include <stdint.h>

struct fake_haptics_data {
	uint32_t start_count;
	uint32_t stop_count;
	bool running;
};

#endif /* FAKE_HAPTICS_H_ */
