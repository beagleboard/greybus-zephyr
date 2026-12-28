/*
 * Copyright (c) 2025 Ayush Singh, BeagleBoard.org
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "greybus/greybus_messages.h"
#include "greybus/greybus_protocols.h"
#include <zephyr/ztest.h>
#include <greybus/greybus.h>
#include <greybus/apbridge.h>
#include <greybus/svc.h>

K_MSGQ_DEFINE(rx_msgq, sizeof(struct gb_msg_with_cport), 2, 1);

static int ap_send(struct gb_interface *intf, struct gb_message *msg, uint16_t cport)
{
	int ret;
	struct gb_message *resp;
	const struct gb_msg_with_cport msg_copy = {
		.cport = cport,
		.msg = msg,
	};

	/* Answer the SVC init handshake so gb_svc_init() can finish */
	if (cport == 0) {
		switch (gb_message_type(msg)) {
		case GB_SVC_TYPE_PROTOCOL_VERSION:
		case GB_SVC_TYPE_SVC_HELLO:
			resp = gb_message_response_alloc_from_req(NULL, 0, msg, GB_OP_SUCCESS);

			ret = gb_apbridge_send(AP_INF_ID, 0, resp);
			zassert_equal(ret, 0, "Failed to send response to SVC");

			gb_message_dealloc(msg);

			return 0;
		}
	}

	ret = k_msgq_put(&rx_msgq, &msg_copy, K_NO_WAIT);
	if (ret < 0) {
		gb_message_dealloc(msg);
	}

	return ret;
}

static struct gb_interface intf = {
	.id = AP_INF_ID,
	.write = ap_send,
};

/* Send a request from AP to SVC and return the response */
static struct gb_message *svc_request(struct gb_message *req)
{
	struct gb_msg_with_cport msg;
	int ret;

	zassert_not_null(req, "Failed to allocate request");

	ret = gb_apbridge_send(AP_INF_ID, 0, req);
	zassert_equal(ret, 0, "Failed to send request to SVC");

	ret = k_msgq_get(&rx_msgq, &msg, K_SECONDS(1));
	zassert_equal(ret, 0, "Expected response from SVC, got nothing");
	zassert_equal(msg.cport, 0, "Expected response from SVC");
	zassert(gb_message_is_response(msg.msg), "Expected a response");

	return msg.msg;
}

/* Receive a request sent by SVC to AP */
static struct gb_message *svc_receive_request(uint8_t type)
{
	struct gb_msg_with_cport msg;
	int ret;

	ret = k_msgq_get(&rx_msgq, &msg, K_SECONDS(1));
	zassert_equal(ret, 0, "Expected request from SVC, got nothing");
	zassert_equal(msg.cport, 0, "Expected request from SVC");
	zassert_false(gb_message_is_response(msg.msg), "Expected a request");
	zassert_equal(gb_message_type(msg.msg), type, "Unexpected request type");

	return msg.msg;
}

/* Reply to a request from SVC with success */
static void svc_reply_success(struct gb_message *req)
{
	struct gb_message *resp;
	int ret;

	resp = gb_message_response_alloc_from_req(NULL, 0, req, GB_OP_SUCCESS);
	zassert_not_null(resp, "Failed to allocate response");

	ret = gb_apbridge_send(AP_INF_ID, 0, resp);
	zassert_equal(ret, 0, "Failed to send response to SVC");
}

static void *greybus_svc_tests_setup(void)
{
	int ret;

	gb_interface_add(&intf);
	gb_apbridge_init();

	ret = gb_svc_init();
	zassert_equal(ret, 0, "Failed to initialize SVC");

	return NULL;
}

static void greybus_svc_tests_teardown(void *fixture)
{
	ARG_UNUSED(fixture);

	gb_svc_deinit();
	gb_interface_remove(AP_INF_ID);
}

ZTEST_SUITE(greybus_svc_tests, NULL, greybus_svc_tests_setup, NULL, NULL,
	    greybus_svc_tests_teardown);

ZTEST(greybus_svc_tests, test_ping)
{
	struct gb_message *resp;

	resp = svc_request(gb_message_request_alloc(0, GB_SVC_TYPE_PING, false));

	zassert_equal(gb_message_type(resp), GB_RESPONSE(GB_SVC_TYPE_PING),
		      "Expected ping response");
	zassert(gb_message_is_success(resp), "Ping failed");
	zassert_equal(gb_message_payload_len(resp), 0, "Unexpected payload length");

	gb_message_dealloc(resp);
}

ZTEST(greybus_svc_tests, test_pwrmon_rail_count_get)
{
	struct gb_message *resp;
	const struct gb_svc_pwrmon_rail_count_get_response *resp_data;

	resp = svc_request(gb_message_request_alloc(0, GB_SVC_TYPE_PWRMON_RAIL_COUNT_GET, false));

	zassert_equal(gb_message_type(resp), GB_RESPONSE(GB_SVC_TYPE_PWRMON_RAIL_COUNT_GET),
		      "Expected rail count response");
	zassert(gb_message_is_success(resp), "Rail count request failed");
	zassert_equal(gb_message_payload_len(resp), sizeof(*resp_data),
		      "Unexpected payload length");

	resp_data = (const struct gb_svc_pwrmon_rail_count_get_response *)resp->payload;
	zassert_equal(resp_data->rail_count, 0, "Expected no power rails");

	gb_message_dealloc(resp);
}

ZTEST(greybus_svc_tests, test_intf_activate)
{
	struct gb_message *resp;
	const struct gb_svc_intf_activate_response *resp_data;
	const struct gb_svc_intf_activate_request req_data = {
		.intf_id = INTF_START_ID,
	};

	resp = svc_request(gb_message_request_alloc_with_payload(&req_data, sizeof(req_data),
								 GB_SVC_TYPE_INTF_ACTIVATE, false));

	zassert_equal(gb_message_type(resp), GB_RESPONSE(GB_SVC_TYPE_INTF_ACTIVATE),
		      "Expected interface activate response");
	zassert(gb_message_is_success(resp), "Interface activate failed");
	zassert_equal(gb_message_payload_len(resp), sizeof(*resp_data),
		      "Unexpected payload length");

	resp_data = (const struct gb_svc_intf_activate_response *)resp->payload;
	zassert_equal(resp_data->status, GB_SVC_OP_SUCCESS, "Invalid status");
	zassert_equal(resp_data->intf_type, GB_SVC_INTF_TYPE_GREYBUS, "Invalid interface type");

	gb_message_dealloc(resp);
}

ZTEST(greybus_svc_tests, test_module_inserted)
{
	int ret;
	struct gb_message *req;
	const struct gb_svc_module_inserted_request *req_data;

	ret = gb_svc_send_module_inserted(INTF_START_ID, 1, 0);
	zassert_equal(ret, 0, "Failed to send module inserted");

	req = svc_receive_request(GB_SVC_TYPE_MODULE_INSERTED);
	zassert_equal(gb_message_payload_len(req), sizeof(*req_data), "Unexpected payload length");

	req_data = (const struct gb_svc_module_inserted_request *)req->payload;
	zassert_equal(req_data->primary_intf_id, INTF_START_ID, "Invalid interface ID");
	zassert_equal(req_data->intf_count, 1, "Invalid interface count");
	zassert_equal(req_data->flags, 0, "Invalid flags");

	svc_reply_success(req);
	gb_message_dealloc(req);
}

ZTEST(greybus_svc_tests, test_module_removed)
{
	int ret;
	struct gb_message *req;
	const struct gb_svc_module_removed_request *req_data;

	ret = gb_svc_send_module_removed(INTF_START_ID);
	zassert_equal(ret, 0, "Failed to send module removed");

	req = svc_receive_request(GB_SVC_TYPE_MODULE_REMOVED);
	zassert_equal(gb_message_payload_len(req), sizeof(*req_data), "Unexpected payload length");

	req_data = (const struct gb_svc_module_removed_request *)req->payload;
	zassert_equal(req_data->primary_intf_id, INTF_START_ID, "Invalid interface ID");

	svc_reply_success(req);
	gb_message_dealloc(req);
}

ZTEST(greybus_svc_tests, test_unsupported_request)
{
	struct gb_message *resp;

	resp = svc_request(gb_message_request_alloc(0, GB_SVC_TYPE_INTF_EJECT, false));

	zassert_equal(gb_message_type(resp), GB_RESPONSE(GB_SVC_TYPE_INTF_EJECT),
		      "Expected eject response");
	zassert_equal(resp->header.result, GB_OP_INVALID, "Expected invalid result");

	gb_message_dealloc(resp);
}

/* Requests that are too short to hold their payload should be rejected */
static void svc_check_short_request(uint8_t type)
{
	struct gb_message *resp;

	resp = svc_request(gb_message_request_alloc(1, type, false));

	zassert_equal(gb_message_type(resp), GB_RESPONSE(type), "Unexpected response type");
	zassert_equal(resp->header.result, GB_OP_INVALID, "Expected invalid result");

	gb_message_dealloc(resp);
}

ZTEST(greybus_svc_tests, test_conn_create_short_request)
{
	svc_check_short_request(GB_SVC_TYPE_CONN_CREATE);
}

ZTEST(greybus_svc_tests, test_conn_destroy_short_request)
{
	svc_check_short_request(GB_SVC_TYPE_CONN_DESTROY);
}

ZTEST(greybus_svc_tests, test_intf_set_pwrm_short_request)
{
	svc_check_short_request(GB_SVC_TYPE_INTF_SET_PWRM);
}
