/*
 * Copyright 2021 Gaël PORTAY <gael.portay@collabora.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#pragma once

#include <fwupdplugin.h>

/* never write the flash status register, nor change the write-protect GPIO */
#define FU_GENESYS_SCALER_DEVICE_FLAG_KEEP_FLASH_PROTECTION "keep-flash-protection"

#define FU_TYPE_GENESYS_SCALER_DEVICE (fu_genesys_scaler_device_get_type())
G_DECLARE_DERIVABLE_TYPE(FuGenesysScalerDevice,
			 fu_genesys_scaler_device,
			 FU,
			 GENESYS_SCALER_DEVICE,
			 FuDevice)

struct _FuGenesysScalerDeviceClass {
	FuDeviceClass parent_class;
};

FuGenesysScalerDevice *
fu_genesys_scaler_device_new(FuDevice *proxy);
gboolean
fu_genesys_scaler_device_ensure_vendor_commands(FuGenesysScalerDevice *self, GError **error);
guint32
fu_genesys_scaler_device_get_sector_size(FuGenesysScalerDevice *self);
guint32
fu_genesys_scaler_device_get_page_size(FuGenesysScalerDevice *self);
guint32
fu_genesys_scaler_device_get_cfi_flash_id(FuGenesysScalerDevice *self);
gboolean
fu_genesys_scaler_device_read_flash(FuGenesysScalerDevice *self,
				    guint addr,
				    guint8 *buf,
				    guint bufsz,
				    FuProgress *progress,
				    GError **error);
gboolean
fu_genesys_scaler_device_read_flash_id(FuGenesysScalerDevice *self,
				       guint32 *flash_id,
				       GError **error);
gboolean
fu_genesys_scaler_device_flash_control_sector_erase(FuGenesysScalerDevice *self,
						    guint addr,
						    GError **error);
gboolean
fu_genesys_scaler_device_flash_control_page_program(FuGenesysScalerDevice *self,
						    guint addr,
						    const guint8 *buf,
						    guint bufsz,
						    FuProgress *progress,
						    GError **error);
gboolean
fu_genesys_scaler_device_get_ddcci_data(FuGenesysScalerDevice *self,
					guint8 cmd,
					guint8 *buf,
					guint bufsz,
					GError **error);
