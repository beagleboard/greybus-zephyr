/*
 * Copyright (c) 2025 Ayush Singh, BeagleBoard.org
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "greybus/greybus_messages.h"
#include "greybus/greybus_protocols.h"
#include <zephyr/ztest.h>
#include <greybus/greybus.h>
#include <greybus-utils/manifest.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/serial/uart_emul.h>

#define TX_DATA_SIZE 128

static const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(euart0));

struct gb_msg_with_cport gb_transport_get_message(void);

static void *cport_connected(void)
{
	struct gb_msg_with_cport resp;
	struct gb_control_connected_request *req_data;
	struct gb_message *msg =
		gb_message_request_alloc(sizeof(*req_data), GB_CONTROL_TYPE_CONNECTED, false);

	req_data = (struct gb_control_connected_request *)msg->payload;
	req_data->cport_id = sys_cpu_to_le16(1);

	greybus_rx_handler(0, msg);
	resp = gb_transport_get_message();
	zassert_equal(resp.cport, 0, "Invalid Cport");
	zassert(gb_message_is_success(resp.msg), "Connected request failed");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response");

	gb_message_dealloc(resp.msg);

	return NULL;
}

ZTEST_SUITE(greybus_uart_tests, NULL, cport_connected, NULL, NULL, NULL);

ZTEST(greybus_uart_tests, test_cport_count)
{
	zassert_equal(GREYBUS_CPORT_COUNT, 2, "Invalid number of cports");
}

ZTEST(greybus_uart_tests, test_send_data)
{
	int i, ret;
	uint8_t buf[TX_DATA_SIZE];
	struct gb_msg_with_cport resp;
	struct gb_uart_send_data_request *req_data;
	const struct gb_uart_receive_credits_request *req_credits_data;
	struct gb_message *req = gb_message_request_alloc(sizeof(*req_data) + TX_DATA_SIZE,
							  GB_UART_TYPE_SEND_DATA, false);

	req_data = (struct gb_uart_send_data_request *)req->payload;
	req_data->size = sys_cpu_to_le16(TX_DATA_SIZE);
	for (i = 0; i < TX_DATA_SIZE; i++) {
		req_data->data[i] = i;
	}

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_UART_TYPE_SEND_DATA),
		      "Invalid response type");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

	gb_message_dealloc(resp.msg);

	/* Handle receive credits request */
	resp = gb_transport_get_message();
	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_UART_TYPE_RECEIVE_CREDITS,
		      "Invalid response type");
	zassert_equal(gb_message_payload_len(resp.msg), sizeof(*req_credits_data),
		      "Invalid response size");
	req_credits_data = (const struct gb_uart_receive_credits_request *)resp.msg->payload;
	zassert_equal(sys_le16_to_cpu(req_credits_data->count), TX_DATA_SIZE,
		      "Invalid receive credits request");

	gb_message_dealloc(resp.msg);

	ret = uart_emul_get_tx_data(dev, buf, ARRAY_SIZE(buf));
	zassert_equal(ret, TX_DATA_SIZE, "Invalid tx data");
	for (i = 0; i < TX_DATA_SIZE; i++) {
		zassert_equal(buf[i], i, "Invalid tx data");
	}
}

ZTEST(greybus_uart_tests, test_send_data_invalid_size)
{
	struct gb_msg_with_cport resp;
	struct gb_uart_send_data_request *req_data;
	struct gb_message *req =
		gb_message_request_alloc(sizeof(*req_data) + 4, GB_UART_TYPE_SEND_DATA, false);

	req_data = (struct gb_uart_send_data_request *)req->payload;
	/* Claim more data than the request actually contains. */
	req_data->size = sys_cpu_to_le16(8);

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_UART_TYPE_SEND_DATA),
		      "Invalid response type");
	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected GB_OP_INVALID");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_uart_tests, test_send_data_short_message)
{
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc(1, GB_UART_TYPE_SEND_DATA, false);

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_UART_TYPE_SEND_DATA),
		      "Invalid response type");
	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected GB_OP_INVALID");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

	gb_message_dealloc(resp.msg);
}

static void rx_data(uint8_t buf[], size_t len)
{
	struct gb_msg_with_cport req;
	const struct gb_uart_recv_data_request *req_data;
	size_t pos = 0;

	do {
		req = gb_transport_get_message();
		zassert_equal(req.cport, 1, "Invalid cport");
		zassert_equal(gb_message_type(req.msg), GB_UART_TYPE_RECEIVE_DATA,
			      "Invalid response type");
		zassert(gb_message_payload_len(req.msg) > sizeof(*req_data),
			"Invalid response size");

		req_data = (const struct gb_uart_recv_data_request *)req.msg->payload;

		memcpy(buf + pos, req_data->data, sys_le16_to_cpu(req_data->size));

		pos += sys_le16_to_cpu(req_data->size);

		gb_message_dealloc(req.msg);
	} while (pos < len);
}

ZTEST(greybus_uart_tests, test_receive_data)
{
	int i, ret;
	uint8_t buf[TX_DATA_SIZE];

	for (i = 0; i < TX_DATA_SIZE; i++) {
		buf[i] = i;
	}

	ret = uart_emul_put_rx_data(dev, buf, ARRAY_SIZE(buf));
	zassert_equal(ret, ARRAY_SIZE(buf), "Failed to write to uart");

	memset(buf, 0, sizeof(buf));
	rx_data(buf, ARRAY_SIZE(buf));

	for (i = 0; i < TX_DATA_SIZE; i++) {
		zassert_equal(buf[i], i, "Invalid tx data");
	}
}

static void send_line_coding(uint32_t rate, uint8_t format, uint8_t parity, uint8_t data_bits,
			     uint8_t flow_control, uint8_t expected_result)
{
	struct gb_msg_with_cport resp;
	struct gb_uart_set_line_coding_request *req_data;
	struct gb_message *req =
		gb_message_request_alloc(sizeof(*req_data), GB_UART_TYPE_SET_LINE_CODING, false);

	req_data = (struct gb_uart_set_line_coding_request *)req->payload;
	req_data->rate = sys_cpu_to_le32(rate);
	req_data->format = format;
	req_data->parity = parity;
	req_data->data_bits = data_bits;
	req_data->flow_control = flow_control;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_UART_TYPE_SET_LINE_CODING),
		      "Invalid response type");
	zassert_equal(resp.msg->header.result, expected_result, "Unexpected line coding result");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_uart_tests, test_set_line_coding)
{
	struct uart_config cfg = {0};

	send_line_coding(115200, GB_SERIAL_1_STOP_BITS, GB_SERIAL_NO_PARITY, 8,
			 GB_SERIAL_AUTO_RTSCTS_EN, GB_OP_SUCCESS);
	zassert_ok(uart_config_get(dev, &cfg), "Failed to get UART config");
	zassert_equal(cfg.baudrate, 115200, "Invalid baudrate");
	zassert_equal(cfg.stop_bits, UART_CFG_STOP_BITS_1, "Invalid stop bits");
	zassert_equal(cfg.parity, UART_CFG_PARITY_NONE, "Invalid parity");
	zassert_equal(cfg.data_bits, UART_CFG_DATA_BITS_8, "Invalid data bits");
	zassert_equal(cfg.flow_ctrl, UART_CFG_FLOW_CTRL_RTS_CTS, "Invalid flow control");

	send_line_coding(9600, GB_SERIAL_2_STOP_BITS, GB_SERIAL_EVEN_PARITY, 7, 0, GB_OP_SUCCESS);
	zassert_ok(uart_config_get(dev, &cfg), "Failed to get UART config");
	zassert_equal(cfg.baudrate, 9600, "Invalid baudrate");
	zassert_equal(cfg.stop_bits, UART_CFG_STOP_BITS_2, "Invalid stop bits");
	zassert_equal(cfg.parity, UART_CFG_PARITY_EVEN, "Invalid parity");
	zassert_equal(cfg.data_bits, UART_CFG_DATA_BITS_7, "Invalid data bits");
	zassert_equal(cfg.flow_ctrl, UART_CFG_FLOW_CTRL_NONE, "Invalid flow control");

	send_line_coding(115200, GB_SERIAL_1_STOP_BITS, GB_SERIAL_NO_PARITY, 8, 0xff,
			 GB_OP_INVALID);
}

static void send_control_line_state(uint8_t control)
{
	struct gb_msg_with_cport resp;
	struct gb_uart_set_control_line_state_request *req_data;
	struct gb_message *req = gb_message_request_alloc(
		sizeof(*req_data), GB_UART_TYPE_SET_CONTROL_LINE_STATE, false);

	req_data = (struct gb_uart_set_control_line_state_request *)req->payload;
	req_data->control = control;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert(gb_message_is_success(resp.msg), "Set control line state failed");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_UART_TYPE_SET_CONTROL_LINE_STATE),
		      "Invalid response type");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_uart_tests, test_set_control_line_state)
{
	uint32_t dtr = 0;
	uint32_t rts = 0;

	send_control_line_state(GB_UART_CTRL_DTR | GB_UART_CTRL_RTS);
	zassert_ok(uart_emul_get_line_ctrl(dev, UART_LINE_CTRL_DTR, &dtr), "Failed to get DTR");
	zassert_ok(uart_emul_get_line_ctrl(dev, UART_LINE_CTRL_RTS, &rts), "Failed to get RTS");
	zassert_not_equal(dtr, 0, "DTR should be asserted");
	zassert_not_equal(rts, 0, "RTS should be asserted");

	send_control_line_state(0);
	zassert_ok(uart_emul_get_line_ctrl(dev, UART_LINE_CTRL_DTR, &dtr), "Failed to get DTR");
	zassert_ok(uart_emul_get_line_ctrl(dev, UART_LINE_CTRL_RTS, &rts), "Failed to get RTS");
	zassert_equal(dtr, 0, "DTR should be cleared");
	zassert_equal(rts, 0, "RTS should be cleared");
}

ZTEST(greybus_uart_tests, test_short_payload)
{
	static const struct {
		uint8_t type;
		size_t len;
	} ops[] = {
		{GB_UART_TYPE_SET_LINE_CODING, sizeof(struct gb_uart_set_line_coding_request)},
		{GB_UART_TYPE_SET_CONTROL_LINE_STATE,
		 sizeof(struct gb_uart_set_control_line_state_request)},
	};
	struct gb_msg_with_cport resp;

	for (size_t i = 0; i < ARRAY_SIZE(ops); i++) {
		/* One byte less than required */
		greybus_rx_handler(1, gb_message_request_alloc(ops[i].len - 1, ops[i].type, false));
		resp = gb_transport_get_message();

		zassert_equal(resp.cport, 1, "Invalid cport");
		zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(ops[i].type),
			      "Invalid response type");
		zassert_equal(resp.msg->header.result, GB_OP_INVALID,
			      "Expected GB_OP_INVALID for type %u", ops[i].type);
		zassert_equal(gb_message_payload_len(resp.msg), 0, "Invalid response size");

		gb_message_dealloc(resp.msg);
	}
}
