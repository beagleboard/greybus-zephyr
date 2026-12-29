/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZEPHYR_DRIVERS_VIDEO_FAKE_CAMERA_H_
#define ZEPHYR_DRIVERS_VIDEO_FAKE_CAMERA_H_

#include <zephyr/drivers/video.h>

/* Supply a zero-terminated static format table, or NULL to simulate a device error. */
void fake_camera_set_formats(const struct video_format_cap *formats);

#endif /* ZEPHYR_DRIVERS_VIDEO_FAKE_CAMERA_H_ */
