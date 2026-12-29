/**
 * Copyright (c) 2015 Google, Inc.
 * Copyright (c) 2026 Pavithra C.P, BeagleBoard.org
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

#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/video.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/byteorder.h>
#include "greybus_heap.h"
#include <greybus/greybus.h>
#include <greybus/greybus_protocols.h>
#include "greybus_transport.h"
#include "greybus_internal.h"
#include "greybus_camera.h"

LOG_MODULE_REGISTER(greybus_camera, CONFIG_GREYBUS_LOG_LEVEL);

#define GB_CAMERA_VERSION_MAJOR 0
#define GB_CAMERA_VERSION_MINOR 1

#define GB_CAM_OP_INVALID_STATE 0x80

#define GB_CAM_DT_NOT_USED 0x00

#define STATE_REMOVED      0
#define STATE_INSERTED     1
#define STATE_UNCONFIGURED 2
#define STATE_CONFIGURED   3
#define STATE_STREAMING    4

/**
 * @brief Handler for the protocol version operation
 * returns the supported Greubus Camera Class major and minor version numbers to the host.
 * @param cport- The CPort number
 * @param msg- The incoming greybus message request
 */
static void gb_camera_protocol_version(uint16_t cport, struct gb_message *msg)
{
	const struct gb_camera_version_response response = {
		.major = GB_CAMERA_VERSION_MAJOR,
		.minor = GB_CAMERA_VERSION_MINOR,
	};

	gb_transport_message_response_success_send(msg, &response, sizeof(response), cport);
}

/**
 * @brief Handler for the capabilities operation.
 * This queries the underlying zephyr video device for supported formats and the resolution, then
 * translates them into the Greybus ExtCSI payload format, and dynamically allocates the response
 * buffer to send back
 *
 * @note Currently, this translation explicitly maps only the JPEG format (VIDEO_PX_FMT_JPEG) and
 * stubs the framerate to a default 30fps. Support for mapping additional Zephyr pixel formats to
 * greybus formats should be expanded here in the future.
 *
 * @param data- Pointer to camera driver data
 * @param cport- The CPort number
 * @param msg- Incoming greybus message request
 */
static void gb_camera_capabilities(uint16_t cport, struct gb_message *msg,
				   const struct gb_camera_driver_data *data)
{
	struct gb_camera_capabilities_response *response;
	struct video_caps vcaps;
	struct gb_camera_csi_params *csi_header;
	struct gb_camera_format_desc *format;
	size_t payload_size, total_size;
	uint8_t num_formats = 0;
	int ret, i;

	if (data == NULL || data->info.state < STATE_UNCONFIGURED) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	vcaps.type = VIDEO_BUF_TYPE_OUTPUT;
	ret = video_get_caps(data->dev, &vcaps);
	if (ret) {
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	while (vcaps.format_caps[num_formats].pixelformat != 0) {
		num_formats++;
	}
	if (num_formats == 0) {
		LOG_ERR("No video formats found from device");
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	payload_size = sizeof(struct gb_camera_csi_params) +
		       (num_formats * sizeof(struct gb_camera_format_desc));
	total_size = sizeof(*response) + payload_size;

	response = gb_alloc(total_size);
	if (!response) {
		gb_transport_message_empty_response_send(msg, GB_OP_NO_MEMORY, cport);
		return;
	}
	memset(response, 0, total_size);

	csi_header = (struct gb_camera_csi_params *)&response->capabilities[0];
	format = (struct gb_camera_format_desc *)&response
			 ->capabilities[sizeof(struct gb_camera_csi_params)];

	csi_header->num_formats = num_formats;

	for (i = 0; i < num_formats; i++) {
		/* Map Pixel Format (Zephyr V4L2-style macro -> Greybus macro) */
		if (vcaps.format_caps[i].pixelformat == VIDEO_PIX_FMT_JPEG) {
			format[i].format = sys_cpu_to_le32(GB_CAMERA_CAP_FMT_JPEG);
		} else {
			format[i].format = sys_cpu_to_le32(0);
			LOG_WRN("Unsupported pixel format found during translation");
		}

		format[i].width = sys_cpu_to_le16(vcaps.format_caps[i].width_max);
		format[i].height = sys_cpu_to_le16(vcaps.format_caps[i].height_max);
		format[i].fps = sys_cpu_to_le16(30); // safe default
	}

	gb_transport_message_response_success_send(msg, response, total_size, cport);

	gb_free(response);
}

/**
 * @brief Handler for the configure streams operation
 * @param cport- the CPort number
 * @param msg- incoming gb message request
 * @param data- pointer to camera driver data
 */
static void gb_camera_configure_streams(uint16_t cport, struct gb_message *msg,
					const struct gb_camera_driver_data *data)
{
	struct gb_camera_driver_data *drv_data = (struct gb_camera_driver_data *)data;
	struct video_format hw_fmt;
	struct gb_camera_configure_streams_request *req;
	struct gb_camera_configure_streams_response *resp;
	struct gb_camera_stream_config_request *stream_req;
	struct gb_camera_stream_config_response *stream_resp;
	size_t expected_req_size, resp_size, payload_size;
	uint64_t max_size;
	uint16_t req_width, req_height, req_format;
	int ret, i;
	uint8_t resp_flags = 0;

	if (drv_data == NULL || drv_data->info.state == STATE_STREAMING) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	payload_size = gb_message_payload_len(msg);
	if (!gb_message_is_valid(msg, sizeof(*req))) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	req = (struct gb_camera_configure_streams_request *)msg->payload;
	if (req->num_streams == 0 || req->num_streams > GB_CAMERA_MAX_STREAMS) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	expected_req_size = sizeof(*req) + (req->num_streams * sizeof(*stream_req));
	if (payload_size != expected_req_size) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}
	resp_size = sizeof(*resp) + (req->num_streams * sizeof(*stream_resp));
	resp = gb_alloc(resp_size);
	if (!resp) {
		gb_transport_message_empty_response_send(msg, GB_OP_NO_MEMORY, cport);
		return;
	}
	memset(resp, 0, resp_size);

	for (i = 0; i < req->num_streams; i++) {
		stream_req = &req->config[i];
		stream_resp = &resp->config[i];

		req_width = sys_le16_to_cpu(stream_req->width);
		req_height = sys_le16_to_cpu(stream_req->height);
		req_format = sys_le16_to_cpu(stream_req->format);

		if (req_width == 0 || req_height == 0) {
			goto err_invalid_stream;
		}

		if (req_format != GB_CAMERA_CAP_FMT_JPEG) {
			resp_flags |= GB_CAMERA_CONFIGURE_STREAMS_ADJUSTED;
			req_format = GB_CAMERA_CAP_FMT_JPEG;
		}

		if (i == 0) {
			hw_fmt.type = VIDEO_BUF_TYPE_OUTPUT;
			hw_fmt.pixelformat = VIDEO_PIX_FMT_JPEG;
			hw_fmt.width = req_width;
			hw_fmt.height = req_height;
			hw_fmt.pitch = 0;
		} else {
			resp_flags |= GB_CAMERA_CONFIGURE_STREAMS_ADJUSTED;
		}

		stream_resp->width = sys_cpu_to_le16(req_width);
		stream_resp->height = sys_cpu_to_le16(req_height);
		stream_resp->format = sys_cpu_to_le16(req_format);

		max_size = (uint64_t)req_width * req_height * 2;

		if (max_size > UINT32_MAX) {
			max_size = UINT32_MAX;
		}

		stream_resp->max_size = sys_cpu_to_le32((uint32_t)max_size);
	}

	ret = video_set_format(drv_data->dev, &hw_fmt);
	if (ret) {
		gb_free(resp);
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	resp->num_streams = req->num_streams;
	resp->flags = resp_flags;

	drv_data->info.state = STATE_CONFIGURED;

	gb_transport_message_response_success_send(msg, resp, resp_size, cport);
	gb_free(resp);
	return;

err_invalid_stream:
	gb_free(resp);
	gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
}

/**
 * @brief Handler for the capture operation.
 * @param cport- the CPort number
 * @param msg- incoming gb message request
 * @param data- pointer to camera driver data
 */
static void gb_camera_capture(uint16_t cport, struct gb_message *msg,
			      const struct gb_camera_driver_data *data)
{
	struct gb_camera_driver_data *drv_data = (struct gb_camera_driver_data *)data;
	struct gb_camera_capture_request *req;
	size_t payload_size;
	uint16_t num_frames;
	int ret;

	if (drv_data == NULL || drv_data->info.state < STATE_CONFIGURED) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	payload_size = gb_message_payload_len(msg);
	if (payload_size != sizeof(*req)) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}

	req = (struct gb_camera_capture_request *)msg->payload;
	num_frames = sys_le16_to_cpu(req->num_frames);
	ret = gb_camera_data_start_stream(&drv_data->data_ctx, num_frames);
	if (ret != 0 && ret != -EALREADY) {
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	if (drv_data->info.state != STATE_STREAMING) {
		ret = video_stream_start(drv_data->dev, VIDEO_BUF_TYPE_OUTPUT);
		if (ret) {
			gb_camera_data_stop_stream(&drv_data->data_ctx);
			gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
			return;
		}
		drv_data->info.state = STATE_STREAMING;
	}

	gb_transport_message_empty_response_send(msg, GB_OP_SUCCESS, cport);
}

/**
 * @brief Handler for the flush operation
 * @param cport- the CPort number
 * @param msg- incoming gb message request
 * @param data- Pointer to camera driver data
 */
static void gb_camera_flush(uint16_t cport, struct gb_message *msg,
			    const struct gb_camera_driver_data *data)
{
	struct gb_camera_driver_data *drv_data = (struct gb_camera_driver_data *)data;
	struct gb_camera_flush_response resp;
	int ret;

	if (drv_data == NULL || drv_data->info.state < STATE_STREAMING) {
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		return;
	}
	gb_camera_data_stop_stream(&drv_data->data_ctx); // data-plane-architecture fix
	ret = video_stream_stop(drv_data->dev, VIDEO_BUF_TYPE_OUTPUT);
	if (ret) {
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	ret = video_driver_flush(drv_data->dev, true);
	if (ret) {
		gb_transport_message_empty_response_send(msg, GB_OP_UNKNOWN_ERROR, cport);
		return;
	}

	drv_data->info.state = STATE_CONFIGURED;

	memset(&resp, 0, sizeof(resp));

	resp.request_id = sys_cpu_to_le32(drv_data->data_ctx.frag_state.frame_id);

	gb_transport_message_response_success_send(msg, &resp, sizeof(resp), cport);
}

/**
 * @brief Callback invoked when the greybus host connects to the camera cport
 * Initializes camera protocol state and binds the Zephyr video device.
 * @param priv- Private driver data pointer
 * @param cport- The CPort number that was connected.
 */
static void gb_camera_connected(const void *priv, uint16_t cport)
{
	struct gb_camera_driver_data *data = (struct gb_camera_driver_data *)priv;
	int ret;

	if (!data) {
		LOG_ERR("No driver data provided in priv!");
		return;
	}

	memset(&data->info, 0, sizeof(data->info));

	if (!device_is_ready(data->dev)) {
		LOG_ERR("Camera device not ready");
		return;
	}

	data->info.state = STATE_UNCONFIGURED;
	ret = gb_camera_data_init(&data->data_ctx, data->dev, cport);
	if (ret != 0) {
		LOG_ERR("Failed to initialize Camera Data Plane!");
	}
}

/**
 * @brief Callbak invoked when the greybus host disconnects.
 * Frees memory resources and also resets the camera states
 * @param priv- Private driver data pointer
 */
static void gb_camera_disconnected(const void *priv)
{
	struct gb_camera_driver_data *data = (struct gb_camera_driver_data *)priv;

	if (data) {
		data->info.state = STATE_REMOVED;
	}
}

/**
 * @brief Main operation handler for the Greybus camera class
 * Routes the inoming greybus messages to their specific handlers based on the operation type.
 * @param priv- Private driver data pointer
 * @param msg- Incoming greybus message request
 * @param cport- The CPort number
 */
static void gb_camera_handler(const void *priv, struct gb_message *msg, uint16_t cport)
{
	const struct gb_camera_driver_data *data = priv;

	switch (gb_message_type(msg)) {
	case GB_CAMERA_TYPE_PROTOCOL_VERSION:
		gb_camera_protocol_version(cport, msg);
		break;
	case GB_CAMERA_TYPE_CAPABILITIES:
		gb_camera_capabilities(cport, msg, data);
		break;
	case GB_CAMERA_TYPE_CONFIGURE_STREAMS:
		gb_camera_configure_streams(cport, msg, data);
		break;
	case GB_CAMERA_TYPE_CAPTURE:
		gb_camera_capture(cport, msg, data);
		break;
	case GB_CAMERA_TYPE_FLUSH:
		gb_camera_flush(cport, msg, data);
		break;
	default:
		LOG_ERR("Invalid type: %d", gb_message_type(msg));
		gb_transport_message_empty_response_send(msg, GB_OP_INVALID, cport);
		break;
	}
}

const struct gb_driver gb_camera_driver = {
	.connected = gb_camera_connected,
	.disconnected = gb_camera_disconnected,
	.op_handler = gb_camera_handler,
};
