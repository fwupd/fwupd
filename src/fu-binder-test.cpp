/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fwupd-remote-private.h"

#include "fu-binder-common.h"
#include "fu-test.h"

static void
fu_binder_remote_missing_func(void)
{
	aidl_fwupd::FwupdRemote r;
	g_autoptr(FwupdRemote) remote = fwupd_remote_new();
	g_autoptr(FwupdRemote) remote2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_remote_set_mtime(remote, G_MAXUINT64);
	r = fu_binder_remote_to_aidl(remote);
	remote2 = fu_binder_remote_from_aidl(r, &error);
	g_assert_no_error(error);
	g_assert_nonnull(remote2);
	g_assert_cmpint(fwupd_remote_get_mtime(remote2), ==, G_MAXUINT64);
}

static void
fu_binder_remote_func(void)
{
	aidl_fwupd::FwupdRemote r;
	g_autoptr(FwupdRemote) remote = fwupd_remote_new();
	g_autoptr(FwupdRemote) remote2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_remote_set_id(remote, "id");
	fwupd_remote_set_kind(remote, FWUPD_REMOTE_KIND_DOWNLOAD);
	fwupd_remote_set_report_uri(remote, "https://fwupd.org/report");
	fwupd_remote_set_metadata_uri(remote, "https://fwupd.org/metadata.xml.gz");
	fwupd_remote_set_firmware_base_uri(remote, "https://fwupd.org/downloads");
	fwupd_remote_set_username(remote, "user");
	fwupd_remote_set_title(remote, "title");
	fwupd_remote_set_privacy_uri(remote, "https://fwupd.org/privacy");
	fwupd_remote_set_agreement(remote, "agreement");
	fwupd_remote_set_checksum_sig(remote, "sha256-abcdef");
	fwupd_remote_set_filename_cache(remote, "/tmp/cache.xml.gz");
	fwupd_remote_set_filename_source(remote, "/etc/fwupd/remotes.d/lvfs.conf");
	fwupd_remote_set_remotes_dir(remote, "/etc/fwupd/remotes.d");
	fwupd_remote_add_flag(remote, FWUPD_REMOTE_FLAG_ENABLED);
	fwupd_remote_add_flag(remote, FWUPD_REMOTE_FLAG_APPROVAL_REQUIRED);
	fwupd_remote_set_priority(remote, 5);
	fwupd_remote_set_mtime(remote, 0x1234);
	fwupd_remote_set_refresh_interval(remote, 86400);

	r = fu_binder_remote_to_aidl(remote);
	remote2 = fu_binder_remote_from_aidl(r, &error);
	g_assert_no_error(error);
	g_assert_nonnull(remote2);

	g_assert_cmpstr(fwupd_remote_get_id(remote2), ==, "id");
	g_assert_cmpint(fwupd_remote_get_kind(remote2), ==, FWUPD_REMOTE_KIND_DOWNLOAD);
	g_assert_cmpstr(fwupd_remote_get_report_uri(remote2), ==, "https://fwupd.org/report");
	g_assert_cmpstr(fwupd_remote_get_metadata_uri(remote2),
			==,
			"https://fwupd.org/metadata.xml.gz");
	g_assert_cmpstr(fwupd_remote_get_firmware_base_uri(remote2),
			==,
			"https://fwupd.org/downloads");
	g_assert_cmpstr(fwupd_remote_get_username(remote2), ==, "user");
	g_assert_cmpstr(fwupd_remote_get_title(remote2), ==, "title");
	g_assert_cmpstr(fwupd_remote_get_privacy_uri(remote2), ==, "https://fwupd.org/privacy");
	g_assert_cmpstr(fwupd_remote_get_agreement(remote2), ==, "agreement");
	g_assert_cmpstr(fwupd_remote_get_filename_cache(remote2), ==, "/tmp/cache.xml.gz");
	g_assert_cmpstr(fwupd_remote_get_filename_source(remote2),
			==,
			"/etc/fwupd/remotes.d/lvfs.conf");
	g_assert_cmpstr(fwupd_remote_get_remotes_dir(remote2), ==, "/etc/fwupd/remotes.d");
	g_assert_true(fwupd_remote_has_flag(remote2, FWUPD_REMOTE_FLAG_ENABLED));
	g_assert_true(fwupd_remote_has_flag(remote2, FWUPD_REMOTE_FLAG_APPROVAL_REQUIRED));
	g_assert_cmpint(fwupd_remote_get_priority(remote2), ==, 5);
	g_assert_cmpint(fwupd_remote_get_mtime(remote2), ==, 0x1234);
	g_assert_cmpint(fwupd_remote_get_refresh_interval(remote2), ==, 86400);

	/* the signature checksum round-trips */
	g_assert_cmpstr(fwupd_remote_get_checksum(remote2), ==, "sha256-abcdef");

	/* metadataUriSig and filenameCacheSig are derived from their parent URIs */
	g_assert_cmpstr(fwupd_remote_get_metadata_uri_sig(remote2),
			==,
			"https://fwupd.org/metadata.xml.gz.jcat");
	g_assert_cmpstr(fwupd_remote_get_filename_cache_sig(remote2), ==, "/tmp/cache.xml.gz.jcat");

	/* the daemon exports but cannot be set on the device */
	g_assert_cmpstr(r.checksumSig.value().c_str(), ==, "sha256-abcdef");
}

static void
fu_binder_release_func(void)
{
	aidl_fwupd::FwupdRelease r;
	g_autoptr(FwupdRelease) release = fwupd_release_new();
	g_autoptr(FwupdRelease) release2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_release_set_id(release, "id");
	fwupd_release_set_remote_id(release, "lvfs");
	fwupd_release_set_name(release, "name");
	fwupd_release_set_version(release, "1.2.3");
	fwupd_release_set_filename(release, "firmware.cab");
	fwupd_release_set_appstream_id(release, "com.hughski.ColorHug.firmware");
	fwupd_release_set_name_variant_suffix(release, "suffix");
	fwupd_release_set_summary(release, "summary");
	fwupd_release_set_description(release, "description");
	fwupd_release_set_branch(release, "stable");
	fwupd_release_set_protocol(release, "com.hughski.colorhug");
	fwupd_release_add_category(release, "X-Device");
	fwupd_release_add_issue(release, "CVE-2023-1234");
	fwupd_release_add_checksum(release, "deadbeef");
	fwupd_release_add_tag(release, "vendor-2021q1");
	fwupd_release_set_license(release, "LGPL-2.1-or-later");
	fwupd_release_add_location(release, "http://foo");
	fwupd_release_set_homepage(release, "https://hughski.com");
	fwupd_release_set_details_url(release, "https://hughski.com/details");
	fwupd_release_set_source_url(release, "https://hughski.com/source");
	fwupd_release_set_sbom_url(release, "https://hughski.com/sbom");
	fwupd_release_set_vendor(release, "Hughski Limited");
	fwupd_release_set_detach_caption(release, "detach");
	fwupd_release_set_detach_image(release, "detach.png");
	fwupd_release_set_update_message(release, "message");
	fwupd_release_set_update_image(release, "update.png");
	fwupd_release_set_size(release, 12345);
	fwupd_release_set_created(release, 0x5678);
	fwupd_release_add_flag(release, FWUPD_RELEASE_FLAG_IS_UPGRADE);
	fwupd_release_set_urgency(release, FWUPD_RELEASE_URGENCY_HIGH);
	fwupd_release_set_install_duration(release, 42);

	r = fu_binder_release_to_aidl(release);
	release2 = fu_binder_release_from_aidl(r, &error);
	g_assert_no_error(error);
	g_assert_nonnull(release2);

	g_assert_cmpstr(fwupd_release_get_id(release2), ==, "id");
	g_assert_cmpstr(fwupd_release_get_remote_id(release2), ==, "lvfs");
	g_assert_cmpstr(fwupd_release_get_name(release2), ==, "name");
	g_assert_cmpstr(fwupd_release_get_version(release2), ==, "1.2.3");
	g_assert_cmpstr(fwupd_release_get_filename(release2), ==, "firmware.cab");
	g_assert_cmpstr(fwupd_release_get_appstream_id(release2),
			==,
			"com.hughski.ColorHug.firmware");
	g_assert_cmpstr(fwupd_release_get_name_variant_suffix(release2), ==, "suffix");
	g_assert_cmpstr(fwupd_release_get_summary(release2), ==, "summary");
	g_assert_cmpstr(fwupd_release_get_description(release2), ==, "description");
	g_assert_cmpstr(fwupd_release_get_branch(release2), ==, "stable");
	g_assert_cmpstr(fwupd_release_get_protocol(release2), ==, "com.hughski.colorhug");
	g_assert_cmpint(fwupd_release_get_categories(release2)->len, ==, 1);
	g_assert_cmpint(fwupd_release_get_issues(release2)->len, ==, 1);
	g_assert_cmpint(fwupd_release_get_checksums(release2)->len, ==, 1);
	g_assert_cmpint(fwupd_release_get_tags(release2)->len, ==, 1);
	g_assert_cmpstr(fwupd_release_get_license(release2), ==, "LGPL-2.1-or-later");
	g_assert_cmpint(fwupd_release_get_locations(release2)->len, ==, 1);
	g_assert_cmpstr(fwupd_release_get_homepage(release2), ==, "https://hughski.com");
	g_assert_cmpstr(fwupd_release_get_details_url(release2), ==, "https://hughski.com/details");
	g_assert_cmpstr(fwupd_release_get_source_url(release2), ==, "https://hughski.com/source");
	g_assert_cmpstr(fwupd_release_get_sbom_url(release2), ==, "https://hughski.com/sbom");
	g_assert_cmpstr(fwupd_release_get_vendor(release2), ==, "Hughski Limited");
	g_assert_cmpstr(fwupd_release_get_detach_caption(release2), ==, "detach");
	g_assert_cmpstr(fwupd_release_get_detach_image(release2), ==, "detach.png");
	g_assert_cmpstr(fwupd_release_get_update_message(release2), ==, "message");
	g_assert_cmpstr(fwupd_release_get_update_image(release2), ==, "update.png");
	g_assert_cmpint(fwupd_release_get_size(release2), ==, 12345);
	g_assert_cmpint(fwupd_release_get_created(release2), ==, 0x5678);
	g_assert_true(fwupd_release_has_flag(release2, FWUPD_RELEASE_FLAG_IS_UPGRADE));
	g_assert_cmpint(fwupd_release_get_urgency(release2), ==, FWUPD_RELEASE_URGENCY_HIGH);
	g_assert_cmpint(fwupd_release_get_install_duration(release2), ==, 42);
}

static void
fu_binder_device_func(void)
{
	aidl_fwupd::FwupdDevice r;
	g_autoptr(FwupdDevice) device = fwupd_device_new();
	g_autoptr(FwupdDevice) device2 = NULL;
	g_autoptr(FwupdRelease) release = fwupd_release_new();
	g_autoptr(GError) error = NULL;

	fwupd_device_set_id(device, "0000000000000000000000000000000000000000");
	fwupd_device_set_parent_id(device, "1111111111111111111111111111111111111111");
	fwupd_device_set_name(device, "name");
	fwupd_device_set_version(device, "1.2.3");
	fwupd_device_set_plugin(device, "plugin");
	fwupd_device_set_serial(device, "123456");
	fwupd_device_set_summary(device, "summary");
	fwupd_device_set_details_url(device, "https://hughski.com");
	fwupd_device_set_branch(device, "stable");
	fwupd_device_set_vendor(device, "Hughski Limited");
	fwupd_device_set_version_lowest(device, "1.0.0");
	fwupd_device_set_version_highest(device, "2.0.0");
	fwupd_device_set_version_bootloader(device, "0.1.2");
	fwupd_device_set_update_error(device, "failed to update");
	fwupd_device_add_instance_id(device, "USB\\VID_273F&PID_1004");
	fwupd_device_add_guid(device, "2082b5e0-7a64-478a-b1b2-e3404fab6dad");
	fwupd_device_add_protocol(device, "com.hughski.colorhug");
	fwupd_device_add_issue(device, "CVE-2023-1234");
	fwupd_device_add_problem(device, FWUPD_DEVICE_PROBLEM_POWER_TOO_LOW);
	fwupd_device_add_checksum(device, "deadbeef");
	fwupd_device_add_vendor_id(device, "USB:0x273F");
	fwupd_device_add_icon(device, "computer");
	fwupd_release_set_version(release, "1.2.4");
	fwupd_device_add_release(device, release);
	fwupd_device_set_flags(device, FWUPD_DEVICE_FLAG_UPDATABLE);
	fwupd_device_add_request_flag(device, FWUPD_REQUEST_FLAG_ALLOW_GENERIC_MESSAGE);
	fwupd_device_set_version_format(device, FWUPD_VERSION_FORMAT_TRIPLET);
	fwupd_device_set_flashes_left(device, 3);
	fwupd_device_set_battery_level(device, 50);
	fwupd_device_set_battery_threshold(device, 10);
	fwupd_device_set_version_raw(device, 0x00010002);
	fwupd_device_set_version_lowest_raw(device, 0x00010000);
	fwupd_device_set_version_highest_raw(device, 0x00020000);
	fwupd_device_set_version_bootloader_raw(device, 0x00000102);
	fwupd_device_set_version_build_date(device, 0x1234);
	fwupd_device_set_install_duration(device, 120);
	fwupd_device_set_created(device, 0x1111);
	fwupd_device_set_modified(device, 0x2222);
	fwupd_device_set_update_state(device, FWUPD_UPDATE_STATE_SUCCESS);
	fwupd_device_set_percentage(device, 75);
	fwupd_device_set_status(device, FWUPD_STATUS_DEVICE_WRITE);

	r = fu_binder_device_to_aidl(device);
	device2 = fu_binder_device_from_aidl(r, &error);
	g_assert_no_error(error);
	g_assert_nonnull(device2);

	g_assert_cmpstr(fwupd_device_get_id(device2),
			==,
			"0000000000000000000000000000000000000000");
	g_assert_cmpstr(fwupd_device_get_parent_id(device2),
			==,
			"1111111111111111111111111111111111111111");
	g_assert_cmpstr(fwupd_device_get_name(device2), ==, "name");
	g_assert_cmpstr(fwupd_device_get_version(device2), ==, "1.2.3");
	g_assert_cmpstr(fwupd_device_get_plugin(device2), ==, "plugin");
	g_assert_cmpstr(fwupd_device_get_serial(device2), ==, "123456");
	g_assert_cmpstr(fwupd_device_get_summary(device2), ==, "summary");
	g_assert_cmpstr(fwupd_device_get_details_url(device2), ==, "https://hughski.com");
	g_assert_cmpstr(fwupd_device_get_branch(device2), ==, "stable");
	g_assert_cmpstr(fwupd_device_get_vendor(device2), ==, "Hughski Limited");
	g_assert_cmpstr(fwupd_device_get_version_lowest(device2), ==, "1.0.0");
	g_assert_cmpstr(fwupd_device_get_version_highest(device2), ==, "2.0.0");
	g_assert_cmpstr(fwupd_device_get_version_bootloader(device2), ==, "0.1.2");
	g_assert_cmpstr(fwupd_device_get_update_error(device2), ==, "failed to update");
	g_assert_cmpint(fwupd_device_get_instance_ids(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_guids(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_protocols(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_issues(device2)->len, ==, 1);
	g_assert_true(fwupd_device_has_problem(device2, FWUPD_DEVICE_PROBLEM_POWER_TOO_LOW));
	g_assert_cmpint(fwupd_device_get_checksums(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_vendor_ids(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_icons(device2)->len, ==, 1);
	g_assert_cmpint(fwupd_device_get_releases(device2)->len, ==, 1);
	g_assert_true(fwupd_device_has_flag(device2, FWUPD_DEVICE_FLAG_UPDATABLE));
	g_assert_cmpint(fwupd_device_get_version_format(device2), ==, FWUPD_VERSION_FORMAT_TRIPLET);
	g_assert_cmpint(fwupd_device_get_flashes_left(device2), ==, 3);
	g_assert_cmpint(fwupd_device_get_battery_level(device2), ==, 50);
	g_assert_cmpint(fwupd_device_get_battery_threshold(device2), ==, 10);
	g_assert_cmpint(fwupd_device_get_version_raw(device2), ==, 0x00010002);
	g_assert_cmpint(fwupd_device_get_version_lowest_raw(device2), ==, 0x00010000);
	g_assert_cmpint(fwupd_device_get_version_highest_raw(device2), ==, 0x00020000);
	g_assert_cmpint(fwupd_device_get_version_bootloader_raw(device2), ==, 0x00000102);
	g_assert_cmpint(fwupd_device_get_version_build_date(device2), ==, 0x1234);
	g_assert_cmpint(fwupd_device_get_install_duration(device2), ==, 120);
	g_assert_cmpint(fwupd_device_get_created(device2), ==, 0x1111);
	g_assert_cmpint(fwupd_device_get_modified(device2), ==, 0x2222);
	g_assert_cmpint(fwupd_device_get_update_state(device2), ==, FWUPD_UPDATE_STATE_SUCCESS);
	g_assert_cmpint(fwupd_device_get_percentage(device2), ==, 75);
	g_assert_cmpint(fwupd_device_get_status(device2), ==, FWUPD_STATUS_DEVICE_WRITE);
}

static void
fu_binder_request_func(void)
{
	aidl_fwupd::FwupdRequest r;
	g_autoptr(FwupdRequest) request = fwupd_request_new();
	g_autoptr(FwupdRequest) request2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_request_set_id(request, FWUPD_REQUEST_ID_REMOVE_REPLUG);
	fwupd_request_set_kind(request, FWUPD_REQUEST_KIND_IMMEDIATE);
	fwupd_request_set_device_id(request, "0000000000000000000000000000000000000000");
	fwupd_request_set_message(request, "message");
	fwupd_request_set_image(request, "image.png");
	fwupd_request_set_created(request, 0x1234);
	fwupd_request_add_flag(request, FWUPD_REQUEST_FLAG_ALLOW_GENERIC_MESSAGE);

	r = fu_binder_request_to_aidl(request);
	request2 = fu_binder_request_from_aidl(r, &error);
	g_assert_no_error(error);
	g_assert_nonnull(request2);

	g_assert_cmpstr(fwupd_request_get_id(request2), ==, FWUPD_REQUEST_ID_REMOVE_REPLUG);
	g_assert_cmpint(fwupd_request_get_kind(request2), ==, FWUPD_REQUEST_KIND_IMMEDIATE);
	g_assert_cmpstr(fwupd_request_get_device_id(request2),
			==,
			"0000000000000000000000000000000000000000");
	g_assert_cmpstr(fwupd_request_get_message(request2), ==, "message");
	g_assert_cmpstr(fwupd_request_get_image(request2), ==, "image.png");
	g_assert_cmpint(fwupd_request_get_created(request2), ==, 0x1234);
	g_assert_true(fwupd_request_has_flag(request2, FWUPD_REQUEST_FLAG_ALLOW_GENERIC_MESSAGE));
}

static void
fu_binder_plugin_func(void)
{
	aidl_fwupd::FwupdPlugin p;
	g_autoptr(FwupdPlugin) plugin = fwupd_plugin_new();
	g_autoptr(FwupdPlugin) plugin2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_plugin_set_name(plugin, "test");
	fwupd_plugin_add_flag(plugin, FWUPD_PLUGIN_FLAG_USER_WARNING);
	fwupd_plugin_add_flag(plugin, FWUPD_PLUGIN_FLAG_CLEAR_UPDATABLE);

	p = fu_binder_plugin_to_aidl(plugin);
	plugin2 = fu_binder_plugin_from_aidl(p, &error);
	g_assert_no_error(error);
	g_assert_nonnull(plugin2);

	g_assert_cmpstr(fwupd_plugin_get_name(plugin2), ==, "test");
	g_assert_true(fwupd_plugin_has_flag(plugin2, FWUPD_PLUGIN_FLAG_USER_WARNING));
	g_assert_true(fwupd_plugin_has_flag(plugin2, FWUPD_PLUGIN_FLAG_CLEAR_UPDATABLE));
	g_assert_false(fwupd_plugin_has_flag(plugin2, FWUPD_PLUGIN_FLAG_NO_HARDWARE));
}

static void
fu_binder_bios_setting_func(void)
{
	aidl_fwupd::FwupdBiosSetting b;
	g_autoptr(FwupdBiosSetting) setting = fwupd_bios_setting_new("name", "/path");
	g_autoptr(FwupdBiosSetting) setting2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_bios_setting_set_id(setting, "com.fwupd.setting");
	fwupd_bios_setting_set_description(setting, "description");
	fwupd_bios_setting_set_current_value(setting, "enabled");
	fwupd_bios_setting_add_possible_value(setting, "enabled");
	fwupd_bios_setting_add_possible_value(setting, "disabled");
	fwupd_bios_setting_set_kind(setting, FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	fwupd_bios_setting_set_read_only(setting, TRUE);
	fwupd_bios_setting_set_lower_bound(setting, 1);
	fwupd_bios_setting_set_upper_bound(setting, 16);
	fwupd_bios_setting_set_scalar_increment(setting, 2);

	b = fu_binder_bios_setting_to_aidl(setting);
	setting2 = fu_binder_bios_setting_from_aidl(b, &error);
	g_assert_no_error(error);
	g_assert_nonnull(setting2);

	g_assert_cmpstr(fwupd_bios_setting_get_id(setting2), ==, "com.fwupd.setting");
	g_assert_cmpstr(fwupd_bios_setting_get_name(setting2), ==, "name");
	g_assert_cmpstr(fwupd_bios_setting_get_path(setting2), ==, "/path");
	g_assert_cmpstr(fwupd_bios_setting_get_description(setting2), ==, "description");
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(setting2), ==, "enabled");
	g_assert_cmpint(fwupd_bios_setting_get_possible_values(setting2)->len, ==, 2);
	g_assert_cmpint(fwupd_bios_setting_get_kind(setting2),
			==,
			FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	g_assert_true(fwupd_bios_setting_get_read_only(setting2));
	g_assert_cmpuint(fwupd_bios_setting_get_flags(setting2),
			 ==,
			 FWUPD_BIOS_SETTING_FLAG_READABLE);
	g_assert_cmpint(fwupd_bios_setting_get_lower_bound(setting2), ==, 1);
	g_assert_cmpint(fwupd_bios_setting_get_upper_bound(setting2), ==, 16);
	g_assert_cmpint(fwupd_bios_setting_get_scalar_increment(setting2), ==, 2);
}

static void
fu_binder_security_attr_func(void)
{
	aidl_fwupd::FwupdSecurityAttr a;
	g_autoptr(FwupdSecurityAttr) attr =
	    fwupd_security_attr_new("org.fwupd.hsi.Uefi.SecureBoot");
	g_autoptr(FwupdSecurityAttr) attr2 = NULL;
	g_autoptr(GError) error = NULL;

	fwupd_security_attr_set_name(attr, "name");
	fwupd_security_attr_set_title(attr, "UEFI Secure Boot");
	fwupd_security_attr_set_description(attr, "description");
	fwupd_security_attr_set_plugin(attr, "uefi");
	fwupd_security_attr_set_url(attr, "https://fwupd.github.io/hsi.html");
	fwupd_security_attr_set_fwupd_version(attr, "2.0.0");
	fwupd_security_attr_set_bios_setting_id(attr, "com.fwupd.setting");
	fwupd_security_attr_set_bios_setting_current_value(attr, "disabled");
	fwupd_security_attr_set_bios_setting_target_value(attr, "enabled");
	fwupd_security_attr_set_kernel_current_value(attr, "0");
	fwupd_security_attr_set_kernel_target_value(attr, "1");
	fwupd_security_attr_add_guid(attr, "2082b5e0-7a64-478a-b1b2-e3404fab6dad");
	fwupd_security_attr_add_obsolete(attr, "org.fwupd.hsi.Old");
	fwupd_security_attr_set_level(attr, FWUPD_SECURITY_ATTR_LEVEL_IMPORTANT);
	fwupd_security_attr_set_result(attr, FWUPD_SECURITY_ATTR_RESULT_ENABLED);
	fwupd_security_attr_set_result_fallback(attr, FWUPD_SECURITY_ATTR_RESULT_NOT_ENABLED);
	fwupd_security_attr_set_result_success(attr, FWUPD_SECURITY_ATTR_RESULT_ENABLED);
	fwupd_security_attr_set_flags(attr, FWUPD_SECURITY_ATTR_FLAG_SUCCESS);
	fwupd_security_attr_set_created(attr, 0x1234);

	a = fu_binder_security_attr_to_aidl(attr);
	attr2 = fu_binder_security_attr_from_aidl(a, &error);
	g_assert_no_error(error);
	g_assert_nonnull(attr2);

	g_assert_cmpstr(fwupd_security_attr_get_appstream_id(attr2),
			==,
			"org.fwupd.hsi.Uefi.SecureBoot");
	g_assert_cmpstr(fwupd_security_attr_get_name(attr2), ==, "name");
	g_assert_cmpstr(fwupd_security_attr_get_title(attr2), ==, "UEFI Secure Boot");
	g_assert_cmpstr(fwupd_security_attr_get_description(attr2), ==, "description");
	g_assert_cmpstr(fwupd_security_attr_get_plugin(attr2), ==, "uefi");
	g_assert_cmpstr(fwupd_security_attr_get_url(attr2), ==, "https://fwupd.github.io/hsi.html");
	g_assert_cmpstr(fwupd_security_attr_get_fwupd_version(attr2), ==, "2.0.0");
	g_assert_cmpstr(fwupd_security_attr_get_bios_setting_id(attr2), ==, "com.fwupd.setting");
	g_assert_cmpstr(fwupd_security_attr_get_bios_setting_current_value(attr2), ==, "disabled");
	g_assert_cmpstr(fwupd_security_attr_get_bios_setting_target_value(attr2), ==, "enabled");
	g_assert_cmpstr(fwupd_security_attr_get_kernel_current_value(attr2), ==, "0");
	g_assert_cmpstr(fwupd_security_attr_get_kernel_target_value(attr2), ==, "1");
	g_assert_cmpint(fwupd_security_attr_get_guids(attr2)->len, ==, 1);
	g_assert_cmpint(fwupd_security_attr_get_obsoletes(attr2)->len, ==, 1);
	g_assert_cmpint(fwupd_security_attr_get_level(attr2),
			==,
			FWUPD_SECURITY_ATTR_LEVEL_IMPORTANT);
	g_assert_cmpint(fwupd_security_attr_get_result(attr2),
			==,
			FWUPD_SECURITY_ATTR_RESULT_ENABLED);
	g_assert_cmpint(fwupd_security_attr_get_result_fallback(attr2),
			==,
			FWUPD_SECURITY_ATTR_RESULT_NOT_ENABLED);
	g_assert_cmpint(fwupd_security_attr_get_result_success(attr2),
			==,
			FWUPD_SECURITY_ATTR_RESULT_ENABLED);
	g_assert_true(fwupd_security_attr_has_flag(attr2, FWUPD_SECURITY_ATTR_FLAG_SUCCESS));
	g_assert_cmpint(fwupd_security_attr_get_created(attr2), ==, 0x1234);
}

static void
fu_binder_remote_error_func(void)
{
	/* apply @mutate to an otherwise-valid default struct and return TRUE if the
	 * conversion correctly rejected the untrusted input */
	auto rejected = [](auto mutate) -> gboolean {
		aidl_fwupd::FwupdRemote r;
		g_autoptr(GError) error = NULL;
		mutate(r);
		if (fu_binder_remote_from_aidl(r, &error) != NULL)
			return FALSE;
		return g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	};
	g_assert_true(rejected([](aidl_fwupd::FwupdRemote &r) { r.kind = -1; }));
	g_assert_true(
	    rejected([](aidl_fwupd::FwupdRemote &r) { r.kind = FWUPD_REMOTE_KIND_LAST; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRemote &r) { r.mtime = -2; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRemote &r) { r.refreshIntervalSec = -1; }));
}

static void
fu_binder_release_error_func(void)
{
	auto rejected = [](auto mutate) -> gboolean {
		aidl_fwupd::FwupdRelease r;
		g_autoptr(GError) error = NULL;
		mutate(r);
		if (fu_binder_release_from_aidl(r, &error) != NULL)
			return FALSE;
		return g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	};
	g_assert_true(rejected([](aidl_fwupd::FwupdRelease &r) { r.size = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRelease &r) { r.created = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRelease &r) { r.urgency = -1; }));
	g_assert_true(
	    rejected([](aidl_fwupd::FwupdRelease &r) { r.urgency = FWUPD_RELEASE_URGENCY_LAST; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRelease &r) { r.installDuration = -1; }));
}

static void
fu_binder_device_error_func(void)
{
	auto rejected = [](auto mutate) -> gboolean {
		aidl_fwupd::FwupdDevice d;
		g_autoptr(GError) error = NULL;
		mutate(d);
		if (fu_binder_device_from_aidl(d, &error) != NULL)
			return FALSE;
		return g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	};
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionFormat = -1; }));
	g_assert_true(rejected(
	    [](aidl_fwupd::FwupdDevice &d) { d.versionFormat = FWUPD_VERSION_FORMAT_LAST; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.flashesLeft = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.batteryLevel = -1; }));
	g_assert_true(rejected(
	    [](aidl_fwupd::FwupdDevice &d) { d.batteryLevel = FWUPD_BATTERY_LEVEL_INVALID + 1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.batteryThreshold = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) {
		d.batteryThreshold = FWUPD_BATTERY_LEVEL_INVALID + 1;
	}));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionRaw = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionLowestRaw = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionHighestRaw = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionBootloaderRaw = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.versionBuildDate = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.installDuration = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.created = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.modified = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.updateState = -1; }));
	g_assert_true(
	    rejected([](aidl_fwupd::FwupdDevice &d) { d.updateState = FWUPD_UPDATE_STATE_LAST; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.percentage = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.percentage = 101; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.status = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) { d.status = FWUPD_STATUS_LAST; }));

	/* an invalid nested release makes the whole device invalid */
	g_assert_true(rejected([](aidl_fwupd::FwupdDevice &d) {
		aidl_fwupd::FwupdRelease rel;
		rel.urgency = -1;
		d.releases = std::vector<std::optional<aidl_fwupd::FwupdRelease>>{rel};
	}));
}

static void
fu_binder_request_error_func(void)
{
	auto rejected = [](auto mutate) -> gboolean {
		aidl_fwupd::FwupdRequest r;
		g_autoptr(GError) error = NULL;
		mutate(r);
		if (fu_binder_request_from_aidl(r, &error) != NULL)
			return FALSE;
		return g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	};
	g_assert_true(rejected([](aidl_fwupd::FwupdRequest &r) { r.kind = -1; }));
	g_assert_true(
	    rejected([](aidl_fwupd::FwupdRequest &r) { r.kind = FWUPD_REQUEST_KIND_LAST; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdRequest &r) { r.created = -1; }));
}

static void
fu_binder_bios_setting_error_func(void)
{
	auto rejected = [](auto mutate) -> gboolean {
		aidl_fwupd::FwupdBiosSetting b;
		g_autoptr(GError) error = NULL;
		mutate(b);
		if (fu_binder_bios_setting_from_aidl(b, &error) != NULL)
			return FALSE;
		return g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_INVALID_DATA);
	};
	/* possibleValues is required, so leave it unset */
	g_assert_true(rejected([](aidl_fwupd::FwupdBiosSetting &) {}));
	/* these are unsigned in fwupd, so a negative AIDL value is rejected */
	g_assert_true(rejected([](aidl_fwupd::FwupdBiosSetting &b) { b.lowerBound = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdBiosSetting &b) { b.upperBound = -1; }));
	g_assert_true(rejected([](aidl_fwupd::FwupdBiosSetting &b) { b.scalarIncrement = -1; }));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/binder/remote", fu_binder_remote_func);
	g_test_add_func("/fwupd/binder/remote/missing", fu_binder_remote_missing_func);
	g_test_add_func("/fwupd/binder/remote/error", fu_binder_remote_error_func);
	g_test_add_func("/fwupd/binder/release", fu_binder_release_func);
	g_test_add_func("/fwupd/binder/release/error", fu_binder_release_error_func);
	g_test_add_func("/fwupd/binder/device", fu_binder_device_func);
	g_test_add_func("/fwupd/binder/device/error", fu_binder_device_error_func);
	g_test_add_func("/fwupd/binder/request", fu_binder_request_func);
	g_test_add_func("/fwupd/binder/request/error", fu_binder_request_error_func);
	g_test_add_func("/fwupd/binder/plugin", fu_binder_plugin_func);
	g_test_add_func("/fwupd/binder/bios-setting", fu_binder_bios_setting_func);
	g_test_add_func("/fwupd/binder/bios-setting/error", fu_binder_bios_setting_error_func);
	g_test_add_func("/fwupd/binder/security-attr", fu_binder_security_attr_func);
	return g_test_run();
}
