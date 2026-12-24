/*
 * Copyright (c) 2025 Ayush Singh, BeagleBoard.org
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/ztest.h>
#include <zephyr/device.h>
#include <greybus/greybus.h>
#include <greybus/greybus_messages.h>
#include <greybus/greybus_protocols.h>
#include <greybus-utils/manifest.h>
#include "fake_haptics.h"

#define VIBRATOR_CPORT 1

struct gb_msg_with_cport gb_transport_get_message(void);

static const struct device *const haptics_dev = DEVICE_DT_GET(DT_NODELABEL(fake_haptics));

static void vibrator_before(void *fixture)
{
	struct fake_haptics_data *data = haptics_dev->data;

	ARG_UNUSED(fixture);

	data->start_count = 0;
	data->stop_count = 0;
	data->running = false;
}

/* Send an empty request of the given type and return the response result. */
static uint8_t vibrator_send(uint8_t type)
{
	struct gb_message *req = gb_message_request_alloc(0, type, false);
	struct gb_msg_with_cport resp;
	uint8_t result;

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(VIBRATOR_CPORT, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, VIBRATOR_CPORT, "Response on wrong cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(type), "Invalid response type");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Response should have no payload");

	result = resp.msg->header.result;
	gb_message_dealloc(resp.msg);

	return result;
}

ZTEST_SUITE(greybus_vibrator_tests, NULL, NULL, vibrator_before, NULL, NULL);

ZTEST(greybus_vibrator_tests, test_cport_count)
{
	zassert_equal(GREYBUS_CPORT_COUNT, 2, "Invalid number of cports");
}

ZTEST(greybus_vibrator_tests, test_vibrator_on)
{
	struct fake_haptics_data *data = haptics_dev->data;

	zassert_true(device_is_ready(haptics_dev), "Haptics device not ready");
	zassert_equal(vibrator_send(GB_VIBRATOR_TYPE_ON), GB_OP_SUCCESS, "ON request failed");
	zassert_equal(data->start_count, 1, "start_output not called once");
	zassert_true(data->running, "Vibrator should be running");
}

ZTEST(greybus_vibrator_tests, test_vibrator_off)
{
	struct fake_haptics_data *data = haptics_dev->data;

	zassert_equal(vibrator_send(GB_VIBRATOR_TYPE_ON), GB_OP_SUCCESS, "ON request failed");
	zassert_equal(vibrator_send(GB_VIBRATOR_TYPE_OFF), GB_OP_SUCCESS, "OFF request failed");
	zassert_equal(data->stop_count, 1, "stop_output not called once");
	zassert_false(data->running, "Vibrator should be stopped");
}

ZTEST(greybus_vibrator_tests, test_invalid_operation)
{
	struct fake_haptics_data *data = haptics_dev->data;

	zassert_equal(vibrator_send(0x7f), GB_OP_INVALID, "Unknown op should be rejected");
	zassert_equal(data->start_count, 0, "start_output should not be called");
	zassert_equal(data->stop_count, 0, "stop_output should not be called");
}
