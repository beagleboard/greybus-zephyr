/*
 * Copyright (c) 2025 Ayush Singh, BeagleBoard.org
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "greybus/greybus_messages.h"
#include <zephyr/ztest.h>
#include <greybus/greybus.h>
#include <greybus-utils/manifest.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/drivers/spi_emul.h>
#include <stdint.h>

#define OP_COUNT     3
#define TRANSFER_BUF 128

static const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(spi0));
static uint8_t observed_word_sizes[4];
static size_t observed_count;

struct gb_msg_with_cport gb_transport_get_message(void);

static int spi_emul_io(const struct emul *target, const struct spi_config *config,
		       const struct spi_buf_set *tx_bufs, const struct spi_buf_set *rx_bufs)
{
	uint8_t *buf;
	size_t i, j;
	if (observed_count < ARRAY_SIZE(observed_word_sizes)) {
		observed_word_sizes[observed_count++] = SPI_WORD_SIZE_GET(config->operation);
	}

	if (tx_bufs) {
		for (i = 0; i < tx_bufs->count; i++) {
			for (j = 0; j < tx_bufs->buffers[i].len; j++) {
				buf = tx_bufs->buffers[i].buf;
				zassert_equal(buf[j], j, "Invalid data");
			}
		}
	}

	if (rx_bufs) {
		for (i = 0; i < rx_bufs->count; i++) {
			for (j = 0; j < rx_bufs->buffers[i].len; j++) {
				buf = rx_bufs->buffers[i].buf;
				buf[j] = j;
			}
		}
	}

	return 0;
}

static const struct spi_emul_api spi_emul_api = {
	.io = spi_emul_io,
};

static const struct device spi_dev = {
	.name = "test-dev",
};

static const struct emul spi_emul_dev = {
	.dev = &spi_dev,
};

static struct spi_emul spi_emul = {
	.target = &spi_emul_dev,
	.api = &spi_emul_api,
	.chipsel = 0,
};

ZTEST_SUITE(greybus_spi_tests, NULL, NULL, NULL, NULL, NULL);

ZTEST(greybus_spi_tests, test_cport_count)
{
	zassert_equal(GREYBUS_CPORT_COUNT, 2, "Invalid number of cports");
}

ZTEST(greybus_spi_tests, test_device_config)
{
	const struct gb_spi_device_config_request req_data = {
		.chip_select = 0,
	};
	const struct gb_spi_device_config_response *resp_data;
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc_with_payload(
		&req_data, sizeof(req_data), GB_SPI_TYPE_DEVICE_CONFIG, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_SPI_TYPE_DEVICE_CONFIG),
		      "Invalid response type");
	zassert(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(gb_message_payload_len(resp.msg), sizeof(*resp_data),
		      "Invalid response size");

	resp_data = (const struct gb_spi_device_config_response *)resp.msg->payload;
	zassert_equal(sys_le16_to_cpu(resp_data->mode), GB_SPI_MODE_CPOL, "Invalid mode");
	zassert_equal(resp_data->bits_per_word, 0, "Invalid bits per word");
	zassert_equal(sys_le32_to_cpu(resp_data->max_speed_hz), 4000000, "Invalid max speed");
	zassert_equal(resp_data->device_type, GB_SPI_SPI_DEV, "Invalid device type");
	zassert_str_equal(resp_data->name, "test-spi-device@0", "Invalid device name");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_device_config_spi_nor)
{
	const struct gb_spi_device_config_request req_data = {
		.chip_select = 1,
	};
	const struct gb_spi_device_config_response *resp_data;
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc_with_payload(
		&req_data, sizeof(req_data), GB_SPI_TYPE_DEVICE_CONFIG, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_SPI_TYPE_DEVICE_CONFIG),
		      "Invalid response type");
	zassert(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(gb_message_payload_len(resp.msg), sizeof(*resp_data),
		      "Invalid response size");

	resp_data = (const struct gb_spi_device_config_response *)resp.msg->payload;
	zassert_equal(sys_le16_to_cpu(resp_data->mode), GB_SPI_MODE_CPHA, "Invalid mode");
	zassert_equal(sys_le32_to_cpu(resp_data->max_speed_hz), 8000000, "Invalid max speed");
	zassert_equal(resp_data->device_type, GB_SPI_SPI_NOR, "Invalid device type");
	zassert_str_equal(resp_data->name, "test-spi-nor@1", "Invalid device name");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_device_config_unknown_chip_select)
{
	const struct gb_spi_device_config_request req_data = {
		.chip_select = 2,
	};
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc_with_payload(
		&req_data, sizeof(req_data), GB_SPI_TYPE_DEVICE_CONFIG, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_SPI_TYPE_DEVICE_CONFIG),
		      "Invalid response type");
	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected invalid result");
	zassert_equal(gb_message_payload_len(resp.msg), 0, "Expected empty payload");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_transfer_unknown_chip_select)
{
	struct gb_spi_transfer_request *req_data;
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc(
		sizeof(*req_data) + sizeof(struct gb_spi_transfer), GB_SPI_TYPE_TRANSFER, false);

	zassert_not_null(req, "Failed to allocate request");
	memset(req->payload, 0, gb_message_payload_len(req));

	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(1);
	req_data->chip_select = 2;
	req_data->transfers[0].len = sys_cpu_to_le32(4);
	req_data->transfers[0].xfer_flags = GB_SPI_XFER_READ;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected invalid result");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_transfer)
{
	int i, ret;
	uint8_t *write_data;
	struct gb_msg_with_cport resp;
	struct gb_spi_transfer_request *req_data;
	struct gb_message *req = gb_message_request_alloc(
		sizeof(*req_data) + sizeof(struct gb_spi_transfer) * OP_COUNT +
			TRANSFER_BUF * (OP_COUNT - 1),
		GB_SPI_TYPE_TRANSFER, false);

	ret = spi_emul_register(dev, &spi_emul);
	if (ret == -EALREADY) {
		ret = 0;
	}
	zassert_equal(ret, 0, "Failed to register spi device");

	memset(req->payload, 0, gb_message_payload_len(req));

	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(OP_COUNT);
	req_data->mode = 0;
	req_data->chip_select = 0;

	write_data = (uint8_t *)&req_data->transfers[OP_COUNT];

	/* Op 1 */
	req_data->transfers[0].speed_hz = sys_cpu_to_le32(10000);
	req_data->transfers[0].len = sys_cpu_to_le32(TRANSFER_BUF);
	req_data->transfers[0].xfer_flags = GB_SPI_XFER_WRITE;
	for (i = 0; i < TRANSFER_BUF; i++) {
		write_data[i] = i;
	}

	/* Op 2 */
	req_data->transfers[1].speed_hz = sys_cpu_to_le32(10000);
	req_data->transfers[1].len = sys_cpu_to_le32(TRANSFER_BUF);
	req_data->transfers[1].xfer_flags = GB_SPI_XFER_READ;

	/* Op 3 Read + Write */
	req_data->transfers[2].speed_hz = sys_cpu_to_le32(10000);
	req_data->transfers[2].len = sys_cpu_to_le32(TRANSFER_BUF);
	req_data->transfers[2].xfer_flags = (GB_SPI_XFER_READ | GB_SPI_XFER_WRITE);
	for (i = 0; i < TRANSFER_BUF; i++) {
		write_data[TRANSFER_BUF + i] = i;
	}

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_SPI_TYPE_TRANSFER),
		      "Invalid response type");
	zassert(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(gb_message_payload_len(resp.msg), TRANSFER_BUF * (OP_COUNT - 1),
		      "Invalid response size");

	for (i = 0; i < TRANSFER_BUF; i++) {
		zassert_equal(resp.msg->payload[i], i, "Unexpected data");
		zassert_equal(resp.msg->payload[TRANSFER_BUF + i], i, "Unexpected data");
	}

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_short_transfer_payload)
{
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc(0, GB_SPI_TYPE_TRANSFER, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected GB_OP_INVALID");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_truncated_transfer_payload)
{
	struct gb_msg_with_cport resp;
	struct gb_spi_transfer_request *req_data;
	struct gb_message *req;

	/* Count = 1, but no transfer descriptor follows the header */
	req = gb_message_request_alloc(sizeof(*req_data), GB_SPI_TYPE_TRANSFER, false);
	zassert_not_null(req, "Failed to allocate request");
	memset(req->payload, 0, gb_message_payload_len(req));
	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(1);

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();
	zassert_equal(resp.msg->header.result, GB_OP_INVALID,
		      "Expected GB_OP_INVALID for short transfers array");
	gb_message_dealloc(resp.msg);

	/* Write descriptor claims 8 bytes, payload only carries 4 */
	req = gb_message_request_alloc(sizeof(*req_data) + sizeof(struct gb_spi_transfer) + 4,
				       GB_SPI_TYPE_TRANSFER, false);
	zassert_not_null(req, "Failed to allocate request");
	memset(req->payload, 0, gb_message_payload_len(req));
	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(1);
	req_data->transfers[0].len = sys_cpu_to_le32(8);
	req_data->transfers[0].xfer_flags = GB_SPI_XFER_WRITE;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();
	zassert_equal(resp.msg->header.result, GB_OP_INVALID,
		      "Expected GB_OP_INVALID for short write payload");
	gb_message_dealloc(resp.msg);

	/* Overflow probe: huge write length must be rejected cleanly */
	req = gb_message_request_alloc(sizeof(*req_data) + sizeof(struct gb_spi_transfer),
				       GB_SPI_TYPE_TRANSFER, false);
	zassert_not_null(req, "Failed to allocate request");
	memset(req->payload, 0, gb_message_payload_len(req));
	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(1);
	req_data->transfers[0].len = sys_cpu_to_le32(UINT32_MAX);
	req_data->transfers[0].xfer_flags = GB_SPI_XFER_WRITE;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();
	zassert_equal(resp.msg->header.result, GB_OP_INVALID,
		      "Expected GB_OP_INVALID for overflowing write length");
	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_invalid_type)
{
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc(0, 0x7f, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(resp.msg->header.result, GB_OP_INVALID, "Expected GB_OP_INVALID");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_transfer_word_size_reset)
{
	int ret;
	uint8_t *write_data;
	struct gb_msg_with_cport resp;
	struct gb_spi_transfer_request *req_data;
	struct gb_message *req;

	ret = spi_emul_register(dev, &spi_emul);
	if (ret == -EALREADY) {
		ret = 0;
	}
	zassert_equal(ret, 0, "Failed to register spi device");

	observed_count = 0;
	memset(observed_word_sizes, 0, sizeof(observed_word_sizes));

	req = gb_message_request_alloc(sizeof(*req_data) + 2 * sizeof(struct gb_spi_transfer) + 2,
				       GB_SPI_TYPE_TRANSFER, false);
	zassert_not_null(req, "Failed to allocate request");
	memset(req->payload, 0, gb_message_payload_len(req));

	req_data = (struct gb_spi_transfer_request *)req->payload;
	req_data->count = sys_cpu_to_le16(2);

	req_data->transfers[0].speed_hz = 10000;
	req_data->transfers[0].len = sys_cpu_to_le32(2);
	req_data->transfers[0].bits_per_word = 8;
	req_data->transfers[0].xfer_flags = GB_SPI_XFER_WRITE;

	req_data->transfers[1].speed_hz = 10000;
	req_data->transfers[1].len = sys_cpu_to_le32(2);
	req_data->transfers[1].bits_per_word = 16;
	req_data->transfers[1].xfer_flags = GB_SPI_XFER_READ;

	write_data = (uint8_t *)&req_data->transfers[2];
	write_data[0] = 0;
	write_data[1] = 1;

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_true(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(observed_count, 2, "Expected 2 SPI transfers");
	zassert_equal(observed_word_sizes[0], 8, "First transfer word size mismatch");
	zassert_equal(observed_word_sizes[1], 16, "Second transfer word size mismatch");

	gb_message_dealloc(resp.msg);
}

ZTEST(greybus_spi_tests, test_master_config)
{
	const struct gb_spi_master_config_response *resp_data;
	struct gb_msg_with_cport resp;
	struct gb_message *req = gb_message_request_alloc(0, GB_SPI_TYPE_MASTER_CONFIG, false);

	zassert_not_null(req, "Failed to allocate request");

	greybus_rx_handler(1, req);
	resp = gb_transport_get_message();

	zassert_equal(resp.cport, 1, "Invalid cport");
	zassert_equal(gb_message_type(resp.msg), GB_RESPONSE(GB_SPI_TYPE_MASTER_CONFIG),
		      "Invalid response type");
	zassert_true(gb_message_is_success(resp.msg), "Request failed");
	zassert_equal(gb_message_payload_len(resp.msg),
		      sizeof(struct gb_spi_master_config_response), "Invalid response size");

	resp_data = (const struct gb_spi_master_config_response *)resp.msg->payload;
	zassert_equal(sys_le32_to_cpu(resp_data->min_speed_hz), 738, "Unexpected min_speed_hz");
	zassert_equal(sys_le32_to_cpu(resp_data->max_speed_hz), 24000000,
		      "Unexpected max_speed_hz");
	zassert_equal(resp_data->num_chipselect, 2, "Invalid number of chip selects");
	gb_message_dealloc(resp.msg);
}
