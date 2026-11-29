/*
 * A new exposure driver based on SDE dim layer for OLED devices
 *
 * Copyright (C) 2012-2014, The Linux Foundation. All rights reserved.
 * Copyright (C) 2019, Devries <therkduan@gmail.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 and
 * only version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#include "dsi_display.h"
#include "sde_crtc.h"
#include "sde_expo_dim_layer.h"

#include <linux/kernel.h>
#include <linux/moduleparam.h>

static int interpolate(int x, int xa, int xb, int ya, int yb)
{
	int bf, factor, plus;
	int sub = 0;

	bf = 2 * (yb - ya) * (x - xa) / (xb - xa);
	factor = bf / 2;
	plus = bf % 2;
	if ((xa - xb) && (yb - ya))
		sub = 2 * (x - xa) * (x - xb) / (yb - ya) / (xa - xb);

	return ya + factor + plus + sub;
}

static int brightness_to_alpha(uint16_t brightness)
{
	int level = ARRAY_SIZE(brightness_alpha_lut);
	int index, alpha;

	for (index = 0; index < ARRAY_SIZE(brightness_alpha_lut); index++) {
		if (brightness_alpha_lut[index][BRIGHTNESS] >= brightness)
			break;
	}

	if (index == 0)
		alpha = brightness_alpha_lut[0][ALPHA];
	else if (index == level)
		alpha = brightness_alpha_lut[level - 1][ALPHA];
	else
		alpha = interpolate(brightness,
			brightness_alpha_lut[index - 1][BRIGHTNESS],
			brightness_alpha_lut[index][BRIGHTNESS],
			brightness_alpha_lut[index - 1][ALPHA],
			brightness_alpha_lut[index][ALPHA]);

	return alpha;
}

/* Stage the dim layer alpha; it is applied on the next atomic commit */
static void set_dim_layer_exposure(uint16_t brightness,
				   struct dsi_display *display)
{
	struct drm_connector *conn = display->drm_conn;
	struct msm_drm_private *priv;
	struct drm_crtc *crtc;

	if (!conn || !conn->state || !conn->state->crtc)
		return;

	crtc = conn->state->crtc;
	if (!crtc->state)
		return;

	priv = crtc->dev->dev_private;
	crtc->funcs->atomic_set_property(crtc, crtc->state,
			priv->crtc_property[CRTC_PROP_DIM_LAYER_EXPO],
			(uint64_t)brightness_to_alpha(brightness));
}

/*
 * Backlight level the panel is held at while the dim layer takes over.
 * A lower value leaves more of each color channel's levels intact under
 * the layer (less banding), but brightness below it goes back to PWM.
 * Takes effect on the next backlight change.
 */
static unsigned int dc_threshold = DIM_THRES_LEVEL;

static int dc_threshold_set(const char *val, const struct kernel_param *kp)
{
	unsigned int v;
	int rc = kstrtouint(val, 0, &v);

	if (rc)
		return rc;
	if (v < DIM_THRES_MIN || v > DIM_THRES_MAX)
		return -EINVAL;
	WRITE_ONCE(dc_threshold, v);
	return 0;
}

static const struct kernel_param_ops dc_threshold_ops = {
	.set = dc_threshold_set,
	.get = param_get_uint,
};

#undef MODULE_PARAM_PREFIX
#define MODULE_PARAM_PREFIX "sde_expo."
module_param_cb(dc_threshold, &dc_threshold_ops, &dc_threshold, 0644);

uint32_t expo_map_dim_level(uint32_t level, struct dsi_display *display)
{
	uint32_t thres = READ_ONCE(dc_threshold);
	uint32_t dim_brightness;

	/* Off stays off: never light the panel up to the threshold */
	if (!level) {
		set_dim_layer_exposure(DIM_THRES_LEVEL, display);
		return 0;
	}

	/* The alpha table is laid out for DIM_THRES_LEVEL; rescale to it */
	dim_brightness = min_t(uint32_t, level / BACKLIGHT_DIM_SCALE, thres);
	dim_brightness = DIV_ROUND_CLOSEST(dim_brightness * DIM_THRES_LEVEL,
					   thres);
	set_dim_layer_exposure(dim_brightness, display);

	/* Below the threshold the panel stays at it; the layer dims instead */
	return max_t(uint32_t, level, thres);
}
