/*
 * Copyright 2026 JS Park <mameforever2@gmail.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fu-lxs-touch-device.h"
#include "fu-lxs-touch-firmware.h"
#include "fu-lxs-touch-sw47702-device.h"
#include "fu-lxs-touch-sw47702-firmware.h"

static FuFirmware *
fu_lxs_touch_test_parse(GType gtype, gsize sz, GError **error)
{
	g_autoptr(FuFirmware) firmware = g_object_new(gtype, NULL);
	g_autoptr(GBytes) blob = g_bytes_new_take(g_malloc0(sz), sz);

	if (!fu_firmware_parse_bytes(firmware, blob, 0x0, FU_FIRMWARE_PARSE_FLAG_NONE, error))
		return NULL;
	fu_firmware_set_bytes(firmware, blob);
	return g_steal_pointer(&firmware);
}

static void
fu_lxs_touch_firmware_func(void)
{
	g_autoptr(FuFirmware) fw_app = NULL;
	g_autoptr(FuFirmware) fw_full = NULL;
	g_autoptr(FuFirmware) fw_bad = NULL;
	g_autoptr(GError) error = NULL;

	/* the original (SW42101) layout must be unchanged */
	fw_app = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_FIRMWARE, 0x1C000, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw_app);
	g_assert_cmphex(fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(fw_app)),
			==,
			0x4000);
	fw_full = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_FIRMWARE, 0x20000, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw_full);
	g_assert_cmphex(fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(fw_full)), ==, 0x0);
	fw_bad = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_FIRMWARE, 0x1D000, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_null(fw_bad);
}

static void
fu_lxs_touch_sw47702_firmware_func(void)
{
	g_autoptr(FuFirmware) fw_full = NULL;
	g_autoptr(FuFirmware) fw_app = NULL;
	g_autoptr(FuFirmware) fw_small = NULL;
	g_autoptr(FuFirmware) fw_bad = NULL;
	g_autoptr(GError) error = NULL;

	/* boot + app: written from flash address 0 */
	fw_full = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE, 0x20000, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw_full);
	g_assert_cmphex(fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(fw_full)), ==, 0x0);

	/* app only: the 12KB bootloader is skipped, so start at 0x3000 */
	fw_app = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE, 0x1D000, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw_app);
	g_assert_cmphex(fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(fw_app)),
			==,
			0x3000);
	fw_small = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE, 0x1000, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fw_small);
	g_assert_cmphex(fu_lxs_touch_firmware_get_offset(FU_LXS_TOUCH_FIRMWARE(fw_small)),
			==,
			0x3000);

	/* app that would overflow the flash */
	fw_bad = fu_lxs_touch_test_parse(FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE, 0x1D001, &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_FILE);
	g_assert_null(fw_bad);
}

static void
fu_lxs_touch_device_defaults_func(void)
{
	g_autoptr(FuDevice) dev_sw47702 = NULL;
	g_autoptr(FuDevice) dev_default = NULL;

	/* SW47702: the DFUP flag, the reset on attach, the result of the update, and the version is
	 * the core one */
	dev_sw47702 = g_object_new(FU_TYPE_LXS_TOUCH_SW47702_DEVICE, NULL);
	g_assert_true(FU_IS_LXS_TOUCH_DEVICE(dev_sw47702));
	g_assert_cmpint(fu_device_get_version_format(dev_sw47702), ==, FWUPD_VERSION_FORMAT_PLAIN);
	g_assert_cmpuint(fu_device_get_firmware_gtype(dev_sw47702),
			 ==,
			 FU_TYPE_LXS_TOUCH_SW47702_FIRMWARE);
	g_assert_true(
	    fu_device_has_private_flag(dev_sw47702, FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT));
	g_assert_true(
	    fu_device_has_private_flag(dev_sw47702, FU_LXS_TOUCH_DEVICE_FLAG_CORE_VERSION_ONLY));
	g_assert_true(fu_device_has_private_flag(dev_sw47702, FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG));
	g_assert_true(
	    fu_device_has_private_flag(dev_sw47702, FU_DEVICE_PRIVATE_FLAG_ENFORCE_REQUIRES));
	g_assert_true(
	    fu_device_has_private_flag(dev_sw47702, FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET));

	/* SW42101 keeps the previous behavior */
	dev_default = g_object_new(FU_TYPE_LXS_TOUCH_DEVICE, NULL);
	g_assert_cmpuint(fu_device_get_firmware_gtype(dev_default), ==, FU_TYPE_LXS_TOUCH_FIRMWARE);
	g_assert_false(
	    fu_device_has_private_flag(dev_default, FU_LXS_TOUCH_DEVICE_FLAG_CHECK_RESULT));
	g_assert_false(
	    fu_device_has_private_flag(dev_default, FU_LXS_TOUCH_DEVICE_FLAG_CORE_VERSION_ONLY));
	g_assert_false(fu_device_has_private_flag(dev_default, FU_LXS_TOUCH_DEVICE_FLAG_DFUP_FLAG));
	g_assert_false(
	    fu_device_has_private_flag(dev_default, FU_LXS_TOUCH_DEVICE_FLAG_ATTACH_RESET));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/lxs-touch/firmware", fu_lxs_touch_firmware_func);
	g_test_add_func("/lxs-touch/sw47702/firmware", fu_lxs_touch_sw47702_firmware_func);
	g_test_add_func("/lxs-touch/device/defaults", fu_lxs_touch_device_defaults_func);
	return g_test_run();
}
