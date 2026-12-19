/*
 * Copyright (c) 2015 Google, Inc.
 * Copyright (c) 2025 Ayush Singh, BeagleBoard.org
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 * 1. Redistributions of source code must retain the above copyright notice,
 * this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 * this list of conditions and the following disclaimer in the documentation
 * and/or other materials provided with the distribution.
 * 3. Neither the name of the copyright holder nor the names of its
 * contributors may be used to endorse or promote products derived from this
 * software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS;
 * OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 * OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
 * ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "greybus_transport.h"
#include <zephyr/drivers/spi.h>
#include <zephyr/logging/log.h>
#include "greybus_spi.h"
#include "greybus_internal.h"

LOG_MODULE_REGISTER(greybus_spi, CONFIG_GREYBUS_LOG_LEVEL);

/**
 * @brief Check that the request header is valid and that the payload is large
 *        enough for the minimum expected request structure.
 *
 * @return true if valid, false otherwise.
 */
static bool gb_spi_payload_valid(const struct gb_message *req, size_t min_payload,
				 size_t *payload_len)
{
	size_t msg_len = gb_hdr_message_len(&req->header);

	if (msg_len < sizeof(struct gb_operation_msg_hdr)) {
		return false;
	}

	*payload_len = msg_len - sizeof(struct gb_operation_msg_hdr);

	return *payload_len >= min_payload;
}

/**
 * @brief Find the DT-described device exposed on a chip select of this controller.
 */
static const struct gb_spi_device_data *gb_spi_find_device(const struct gb_spi_driver_data *data,
							   uint8_t chip_select)
{
	size_t i;

	for (i = 0; i < data->device_num; i++) {
		if (data->devices[i].controller != data->dev) {
			continue;
		}

		if (data->devices[i].chip_select == chip_select) {
			return &data->devices[i];
		}
	}

	return NULL;
}

/**
 * @brief Number of chip selects exposed by this controller.
 *
 * Devices are assumed to occupy chip selects 0..n-1, matching the Greybus
 * protocol (and Linux SPI) model. With no DT-described devices, preserve the
 * legacy single generic device.
 */
static uint8_t gb_spi_num_chipselect(const struct gb_spi_driver_data *data)
{
	uint16_t num = 0;
	size_t i;

	for (i = 0; i < data->device_num; i++) {
		if (data->devices[i].controller != data->dev) {
			continue;
		}

		if (data->devices[i].chip_select + 1U > num) {
			num = data->devices[i].chip_select + 1U;
		}
	}

	if (num == 0) {
		/* No DT-described devices at all: preserve the legacy single
		 * generic device. If the bundle does describe devices but none
		 * belong to this controller, expose no chip selects.
		 */
		return data->device_num == 0 ? 1 : 0;
	}

	return num > UINT8_MAX ? UINT8_MAX : num;
}

/**
 * @brief Returns a set of configuration parameters related to SPI master.
 */
static void gb_spi_protocol_master_config(uint16_t cport, struct gb_message *req,
					  const struct gb_spi_driver_data *data)
{
	struct gb_spi_master_config_response resp_data = {0};

	/* TODO: Zephyr should provide API to get these details */
	resp_data.min_speed_hz = sys_cpu_to_le32(738);
	resp_data.max_speed_hz = sys_cpu_to_le32(24000000);
	resp_data.num_chipselect = gb_spi_num_chipselect(data);

	gb_transport_message_response_success_send(req, &resp_data, sizeof(resp_data), cport);
}

/**
 * @brief Get configuration parameters from chip
 *
 * Returns a set of configuration parameters that related to SPI device is
 * selected.
 */
static void gb_spi_protocol_device_config(uint16_t cport, struct gb_message *req,
					  const struct gb_spi_driver_data *data)
{
	const struct gb_spi_device_config_request *req_data;
	const struct gb_spi_device_data *dev;
	struct gb_spi_device_config_response resp_data = {0};
	size_t payload_len;

	if (!gb_spi_payload_valid(req, sizeof(*req_data), &payload_len)) {
		gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
		return;
	}

	req_data = (const struct gb_spi_device_config_request *)req->payload;
	dev = gb_spi_find_device(data, req_data->chip_select);

	if (dev != NULL) {
		resp_data.mode = sys_cpu_to_le16(dev->mode);
		resp_data.bits_per_word = dev->bits_per_word;
		resp_data.max_speed_hz = sys_cpu_to_le32(dev->config.frequency);
		resp_data.device_type = dev->device_type;
		strncpy(resp_data.name, dev->name, sizeof(resp_data.name) - 1);
	} else if (data->device_num == 0 && req_data->chip_select == 0) {
		/* No SPI devices described in DT: preserve the generic spidev
		 * behaviour for chip select 0.
		 */
		resp_data.max_speed_hz = sys_cpu_to_le32(24000000);
		resp_data.device_type = GB_SPI_SPI_DEV;
		strncpy(resp_data.name, data->dev->name, sizeof(resp_data.name) - 1);
	} else {
		gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
		return;
	}

	gb_transport_message_response_success_send(req, &resp_data, sizeof(resp_data), cport);
}

static int gb_spi_validate_transfer(const struct gb_spi_transfer_request *req_data, uint16_t count,
				    size_t payload_len, size_t *hdr_len, size_t *tx_len,
				    size_t *rx_len)
{
	size_t i;

	if (count == 0 || payload_len < sizeof(*req_data)) {
		return -EINVAL;
	}

	if ((payload_len - sizeof(*req_data)) / sizeof(struct gb_spi_transfer) < count) {
		return -EINVAL;
	}

	*hdr_len = sizeof(*req_data) + count * sizeof(struct gb_spi_transfer);
	*tx_len = 0;
	*rx_len = 0;

	for (i = 0; i < count; i++) {
		const struct gb_spi_transfer *desc = &req_data->transfers[i];
		uint32_t len = sys_le32_to_cpu(desc->len);
		uint8_t flags = desc->xfer_flags;
		uint8_t mask = GB_SPI_XFER_READ | GB_SPI_XFER_WRITE | GB_SPI_XFER_INPROGRESS;

		if ((flags & (GB_SPI_XFER_READ | GB_SPI_XFER_WRITE)) == 0 || (flags & ~mask) != 0) {
			return -EINVAL;
		}

		if (desc->bits_per_word > (SPI_WORD_SIZE_MASK >> SPI_WORD_SIZE_SHIFT)) {
			return -EINVAL;
		}

		if (flags & GB_SPI_XFER_WRITE) {
			if (len > SIZE_MAX - *tx_len) {
				return -EINVAL;
			}
			*tx_len += len;
		}

		if (flags & GB_SPI_XFER_READ) {
			if (len > SIZE_MAX - *rx_len) {
				return -EINVAL;
			}
			*rx_len += len;
		}
	}

	if (*tx_len > payload_len - *hdr_len) {
		return -EINVAL;
	}

	/* Response payload is the concatenated read data. It must fit in the
	 * message size field.
	 */
	if (*rx_len > UINT16_MAX - sizeof(struct gb_operation_msg_hdr)) {
		return -EMSGSIZE;
	}

	return 0;
}

/**
 * @brief Performs a SPI transaction as one or more SPI transfers, defined
 *        in the supplied array.
 */
static void gb_spi_protocol_transfer(uint16_t cport, struct gb_message *req,
				     const struct gb_spi_driver_data *data)
{
	const struct gb_spi_transfer_request *req_data;
	const struct gb_spi_device_data *dev;
	const uint8_t *tx_data;
	struct gb_message *resp;
	struct spi_config conf;
	spi_operation_t base_op;
	uint32_t base_freq;
	size_t payload_len, hdr_len, tx_len, rx_len, resp_pos = 0, i;
	uint16_t count;
	int ret;

	if (!gb_spi_payload_valid(req, sizeof(*req_data), &payload_len)) {
		gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
		return;
	}

	req_data = (const struct gb_spi_transfer_request *)req->payload;
	count = sys_le16_to_cpu(req_data->count);

	if (gb_spi_validate_transfer(req_data, count, payload_len, &hdr_len, &tx_len, &rx_len) !=
	    0) {
		gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
		return;
	}

	dev = gb_spi_find_device(data, req_data->chip_select);
	if (dev == NULL && (data->device_num > 0 || req_data->chip_select != 0)) {
		gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
		return;
	}

	if (req_data->mode & (GB_SPI_MODE_NO_CS | GB_SPI_MODE_3WIRE | GB_SPI_MODE_READY)) {
		LOG_ERR("SPI Mode %u is not supported", req_data->mode);
		gb_transport_message_empty_response_send(req, GB_OP_INTERNAL, cport);
		return;
	}

	if (dev != NULL) {
		conf = dev->config;
		base_freq = dev->config.frequency;
	} else {
		memset(&conf, 0, sizeof(conf));
		conf.peripheral = req_data->chip_select;
		base_freq = 24000000;
	}

	conf.operation |= SPI_OP_MODE_CONTROLLER;
	if (req_data->mode & GB_SPI_MODE_CPHA) {
		conf.operation |= SPI_MODE_CPHA;
	}
	if (req_data->mode & GB_SPI_MODE_CPOL) {
		conf.operation |= SPI_MODE_CPOL;
	}
	if (req_data->mode & GB_SPI_MODE_CS_HIGH) {
		conf.operation |= SPI_CS_ACTIVE_HIGH;
	}
	if (req_data->mode & GB_SPI_MODE_LSB_FIRST) {
		conf.operation |= SPI_TRANSFER_LSB;
	}
	if (req_data->mode & GB_SPI_MODE_LOOP) {
		conf.operation |= SPI_MODE_LOOP;
	}
	base_op = conf.operation;

	resp = gb_message_alloc(rx_len, GB_RESPONSE(GB_SPI_TYPE_TRANSFER),
				sys_le16_to_cpu(req->header.operation_id), GB_OP_SUCCESS);
	if (resp == NULL) {
		gb_transport_message_empty_response_send(req, GB_OP_NO_MEMORY, cport);
		return;
	}

	tx_data = req->payload + hdr_len;

	for (i = 0; i < count; i++) {
		const struct gb_spi_transfer *desc = &req_data->transfers[i];
		struct spi_buf tx_buf = {0};
		struct spi_buf rx_buf = {0};
		const struct spi_buf_set tx_buf_set = {
			.buffers = &tx_buf,
			.count = 1,
		};
		const struct spi_buf_set rx_buf_set = {
			.buffers = &rx_buf,
			.count = 1,
		};
		uint32_t len = sys_le32_to_cpu(desc->len);
		uint32_t speed_hz = sys_le32_to_cpu(desc->speed_hz);
		uint16_t delay_usecs = sys_le16_to_cpu(desc->delay_usecs);
		uint8_t bits_per_word = desc->bits_per_word;

		if (desc->cs_change) {
			LOG_ERR("cs_change not supported");
			gb_message_dealloc(resp);
			gb_transport_message_empty_response_send(req, GB_OP_INTERNAL, cport);
			return;
		}

		if (bits_per_word == 0 && dev != NULL) {
			bits_per_word = dev->bits_per_word;
		}
		if (bits_per_word == 0) {
			bits_per_word = 8;
		}

		conf.frequency = speed_hz != 0 ? speed_hz : base_freq;
		conf.operation = (base_op & ~SPI_WORD_SIZE_MASK) | SPI_WORD_SET(bits_per_word);

		tx_buf.buf = (void *)tx_data;
		tx_buf.len = len;
		rx_buf.buf = resp->payload + resp_pos;
		rx_buf.len = len;

		if ((desc->xfer_flags & GB_SPI_XFER_READ) &&
		    (desc->xfer_flags & GB_SPI_XFER_WRITE)) {
			ret = spi_transceive(data->dev, &conf, &tx_buf_set, &rx_buf_set);
			if (ret < 0) {
				LOG_ERR("SPI transceive failed");
				gb_message_dealloc(resp);
				gb_transport_message_empty_response_send(req, GB_OP_INTERNAL,
									 cport);
				return;
			}

			tx_data += len;
			resp_pos += len;
		} else if (desc->xfer_flags & GB_SPI_XFER_READ) {
			ret = spi_read(data->dev, &conf, &rx_buf_set);
			if (ret < 0) {
				LOG_ERR("SPI read failed");
				gb_message_dealloc(resp);
				gb_transport_message_empty_response_send(req, GB_OP_INTERNAL,
									 cport);
				return;
			}

			resp_pos += len;
		} else if (desc->xfer_flags & GB_SPI_XFER_WRITE) {
			ret = spi_write(data->dev, &conf, &tx_buf_set);
			if (ret < 0) {
				LOG_ERR("SPI write failed");
				gb_message_dealloc(resp);
				gb_transport_message_empty_response_send(req, GB_OP_INTERNAL,
									 cport);
				return;
			}

			tx_data += len;
		} else {
			LOG_ERR("Invalid flag");
			gb_message_dealloc(resp);
			gb_transport_message_empty_response_send(req, GB_OP_INVALID, cport);
			return;
		}

		if (delay_usecs != 0) {
			k_sleep(K_USEC(delay_usecs));
		}
	}

	gb_transport_message_send(resp, cport);
	gb_message_dealloc(resp);
	gb_message_dealloc(req);
}

static void gb_spi_handler(const void *priv, struct gb_message *msg, uint16_t cport)
{
	const struct gb_spi_driver_data *data = priv;

	switch (gb_message_type(msg)) {
	case GB_SPI_TYPE_MASTER_CONFIG:
		return gb_spi_protocol_master_config(cport, msg, data);
	case GB_SPI_TYPE_DEVICE_CONFIG:
		return gb_spi_protocol_device_config(cport, msg, data);
	case GB_SPI_TYPE_TRANSFER:
		return gb_spi_protocol_transfer(cport, msg, data);
	default:
		LOG_ERR("Invalid type");
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
	}
}

const struct gb_driver gb_spi_driver = {
	.op_handler = gb_spi_handler,
};
