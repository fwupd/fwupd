/*
 * Copyright 2026 Advanced Micro Devices Inc.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later OR MIT
 */

#define G_LOG_DOMAIN "FuPldmImage"

#include "config.h"

#include "fu-common.h"
#include "fu-pldm-image.h"

/**
 * FuPldmImage:
 *
 * A component image inside a DMTF DSP0267 PLDM firmware update package.
 *
 * See also: [class@FuPldmFirmware]
 */

typedef struct {
	FuPldmComponentClassification classification;
	guint32 comparison_stamp;
	FuPldmComponentOptions options;
	FuPldmComponentActivationMethod requested_activation_method;
} FuPldmImagePrivate;

G_DEFINE_TYPE_WITH_PRIVATE(FuPldmImage, fu_pldm_image, FU_TYPE_FIRMWARE)
#define GET_PRIVATE(o) (fu_pldm_image_get_instance_private(o))

/**
 * fu_pldm_image_get_classification:
 * @self: a #FuPldmImage
 *
 * Gets the PLDM component classification.
 *
 * Returns: a #FuPldmComponentClassification
 *
 * Since: 2027.1
 **/
FuPldmComponentClassification
fu_pldm_image_get_classification(FuPldmImage *self)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PLDM_IMAGE(self), FU_PLDM_COMPONENT_CLASSIFICATION_UNKNOWN);
	return priv->classification;
}

/**
 * fu_pldm_image_set_classification:
 * @self: a #FuPldmImage
 * @classification: a #FuPldmComponentClassification
 *
 * Sets the PLDM component classification.
 *
 * Since: 2027.1
 **/
void
fu_pldm_image_set_classification(FuPldmImage *self, FuPldmComponentClassification classification)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PLDM_IMAGE(self));
	priv->classification = classification;
}

/**
 * fu_pldm_image_get_comparison_stamp:
 * @self: a #FuPldmImage
 *
 * Gets the PLDM component comparison stamp.
 *
 * Returns: integer value
 *
 * Since: 2027.1
 **/
guint32
fu_pldm_image_get_comparison_stamp(FuPldmImage *self)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PLDM_IMAGE(self), 0);
	return priv->comparison_stamp;
}

/**
 * fu_pldm_image_set_comparison_stamp:
 * @self: a #FuPldmImage
 * @comparison_stamp: integer value
 *
 * Sets the PLDM component comparison stamp.
 *
 * Since: 2027.1
 **/
void
fu_pldm_image_set_comparison_stamp(FuPldmImage *self, guint32 comparison_stamp)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PLDM_IMAGE(self));
	priv->comparison_stamp = comparison_stamp;
}

/**
 * fu_pldm_image_get_options:
 * @self: a #FuPldmImage
 *
 * Gets the PLDM component options bitfield.
 *
 * Returns: a #FuPldmComponentOptions
 *
 * Since: 2027.1
 **/
FuPldmComponentOptions
fu_pldm_image_get_options(FuPldmImage *self)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PLDM_IMAGE(self), FU_PLDM_COMPONENT_OPTIONS_NONE);
	return priv->options;
}

/**
 * fu_pldm_image_set_options:
 * @self: a #FuPldmImage
 * @options: a #FuPldmComponentOptions
 *
 * Sets the PLDM component options bitfield.
 *
 * Since: 2027.1
 **/
void
fu_pldm_image_set_options(FuPldmImage *self, FuPldmComponentOptions options)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PLDM_IMAGE(self));
	priv->options = options;
}

/**
 * fu_pldm_image_get_requested_activation_method:
 * @self: a #FuPldmImage
 *
 * Gets the PLDM component requested activation method bitfield.
 *
 * Returns: a #FuPldmComponentActivationMethod
 *
 * Since: 2027.1
 **/
FuPldmComponentActivationMethod
fu_pldm_image_get_requested_activation_method(FuPldmImage *self)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_val_if_fail(FU_IS_PLDM_IMAGE(self), FU_PLDM_COMPONENT_ACTIVATION_METHOD_NONE);
	return priv->requested_activation_method;
}

/**
 * fu_pldm_image_set_requested_activation_method:
 * @self: a #FuPldmImage
 * @requested_activation_method: a #FuPldmComponentActivationMethod
 *
 * Sets the PLDM component requested activation method bitfield.
 *
 * Since: 2027.1
 **/
void
fu_pldm_image_set_requested_activation_method(
    FuPldmImage *self,
    FuPldmComponentActivationMethod requested_activation_method)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	g_return_if_fail(FU_IS_PLDM_IMAGE(self));
	priv->requested_activation_method = requested_activation_method;
}

static void
fu_pldm_image_export(FuFirmware *firmware,
		     FuFirmwareExportFlags flags,
		     FwupdJsonObject *json_object)
{
	FuPldmImage *self = FU_PLDM_IMAGE(firmware);
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	const gchar *classification =
	    fu_pldm_component_classification_to_string(priv->classification);
	g_autofree gchar *options = fu_pldm_component_options_to_string(priv->options);
	g_autofree gchar *activation_method =
	    fu_pldm_component_activation_method_to_string(priv->requested_activation_method);

	if (classification != NULL)
		fwupd_json_object_add_string(json_object, "classification", classification);
	fwupd_json_object_add_integer(json_object, "comparison_stamp", priv->comparison_stamp);
	if (options != NULL)
		fwupd_json_object_add_string(json_object, "options", options);
	if (activation_method != NULL) {
		fwupd_json_object_add_string(json_object,
					     "requested_activation_method",
					     activation_method);
	}
}

/* every comma-separated token has to be known, as the generated parser ignores the others */
static gboolean
fu_pldm_image_parse_options(const gchar *str, FuPldmComponentOptions *value, GError **error)
{
	g_auto(GStrv) split = g_strsplit(str, ",", -1);
	*value = FU_PLDM_COMPONENT_OPTIONS_NONE;
	for (guint i = 0; split[i] != NULL; i++) {
		FuPldmComponentOptions tmp;
		if (g_strcmp0(split[i], "none") == 0)
			continue;
		tmp = fu_pldm_component_options_from_string(split[i]);
		if (tmp == FU_PLDM_COMPONENT_OPTIONS_NONE) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid options: %s",
				    split[i]);
			return FALSE;
		}
		*value |= tmp;
	}
	return TRUE;
}

static gboolean
fu_pldm_image_parse_activation_method(const gchar *str,
				      FuPldmComponentActivationMethod *value,
				      GError **error)
{
	g_auto(GStrv) split = g_strsplit(str, ",", -1);
	*value = FU_PLDM_COMPONENT_ACTIVATION_METHOD_NONE;
	for (guint i = 0; split[i] != NULL; i++) {
		FuPldmComponentActivationMethod tmp;
		if (g_strcmp0(split[i], "none") == 0)
			continue;
		tmp = fu_pldm_component_activation_method_from_string(split[i]);
		if (tmp == FU_PLDM_COMPONENT_ACTIVATION_METHOD_NONE) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid requested_activation_method: %s",
				    split[i]);
			return FALSE;
		}
		*value |= tmp;
	}
	return TRUE;
}

static gboolean
fu_pldm_image_build(FuFirmware *firmware, FwupdJsonObject *json_object, GError **error)
{
	FuPldmImage *self = FU_PLDM_IMAGE(firmware);
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	const gchar *str = NULL;
	gint64 tmp = 0;

	if (!fwupd_json_object_get_string_optional(json_object, "classification", &str, error))
		return FALSE;
	if (str != NULL) {
		priv->classification = fu_pldm_component_classification_from_string(str);
		if (priv->classification == FU_PLDM_COMPONENT_CLASSIFICATION_UNKNOWN &&
		    g_strcmp0(str, "unknown") != 0) {
			g_set_error(error,
				    FWUPD_ERROR,
				    FWUPD_ERROR_INVALID_DATA,
				    "invalid classification: %s",
				    str);
			return FALSE;
		}
	}

	if (!fwupd_json_object_get_integer_with_default(json_object,
							"comparison_stamp",
							&tmp,
							G_MAXUINT32,
							error))
		return FALSE;
	if (tmp < 0 || tmp > G_MAXUINT32) {
		g_set_error(error,
			    FWUPD_ERROR,
			    FWUPD_ERROR_INVALID_DATA,
			    "invalid comparison_stamp: %" G_GINT64_FORMAT,
			    tmp);
		return FALSE;
	}
	priv->comparison_stamp = tmp;

	str = NULL;
	if (!fwupd_json_object_get_string_optional(json_object, "options", &str, error))
		return FALSE;
	if (str != NULL) {
		if (!fu_pldm_image_parse_options(str, &priv->options, error))
			return FALSE;
	}

	str = NULL;
	if (!fwupd_json_object_get_string_optional(json_object,
						   "requested_activation_method",
						   &str,
						   error))
		return FALSE;
	if (str != NULL) {
		if (!fu_pldm_image_parse_activation_method(str,
							   &priv->requested_activation_method,
							   error))
			return FALSE;
	}

	/* success */
	return TRUE;
}

static void
fu_pldm_image_init(FuPldmImage *self)
{
	FuPldmImagePrivate *priv = GET_PRIVATE(self);
	priv->classification = FU_PLDM_COMPONENT_CLASSIFICATION_FIRMWARE;
	priv->comparison_stamp = G_MAXUINT32;
	fu_firmware_add_flag(FU_FIRMWARE(self), FU_FIRMWARE_FLAG_NO_AUTO_DETECTION);
}

static void
fu_pldm_image_class_init(FuPldmImageClass *klass)
{
	FuFirmwareClass *firmware_class = FU_FIRMWARE_CLASS(klass);
	firmware_class->export = fu_pldm_image_export;
	firmware_class->build = fu_pldm_image_build;
	fu_firmware_set_size_max(firmware_class, 128 * FU_MB);
}

/**
 * fu_pldm_image_new:
 *
 * Creates a new #FuPldmImage.
 *
 * Returns: (transfer full): a #FuFirmware
 *
 * Since: 2027.1
 **/
FuFirmware *
fu_pldm_image_new(void)
{
	return FU_FIRMWARE(g_object_new(FU_TYPE_PLDM_IMAGE, NULL));
}
