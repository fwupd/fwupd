/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#include "fwupd-bios-setting.h"
#include "fwupd-codec.h"
#include "fwupd-error.h"
#include "fwupd-test-bios-setting.h"
#include "fwupd-test.h"

static void
fwupd_bios_settings_raw_func(void)
{
	gboolean ret;
	g_autoptr(FwupdTestBiosSetting) setting = fwupd_test_bios_setting_new();
	g_autoptr(GError) error = NULL;

	fwupd_bios_setting_set_id(FWUPD_BIOS_SETTING(setting), "test");
	fwupd_bios_setting_set_kind(FWUPD_BIOS_SETTING(setting),
				    FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	fwupd_bios_setting_add_possible_value(FWUPD_BIOS_SETTING(setting), "False");
	fwupd_bios_setting_add_possible_value(FWUPD_BIOS_SETTING(setting), "True");
	fwupd_test_bios_setting_set_value_raw(setting, "True");
	ret = fwupd_bios_setting_setup(FWUPD_BIOS_SETTING(setting), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"True");

	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "False", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"False");
	g_assert_cmpstr(fwupd_test_bios_setting_get_value_raw(setting), ==, "False");
}

static void
fwupd_bios_settings_raw_mapped_func(void)
{
	gboolean ret;
	g_autoptr(FwupdTestBiosSetting) setting = fwupd_test_bios_setting_new();
	g_autoptr(GError) error = NULL;

	fwupd_bios_setting_set_id(FWUPD_BIOS_SETTING(setting), "test");
	fwupd_bios_setting_set_kind(FWUPD_BIOS_SETTING(setting),
				    FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	fwupd_bios_setting_add_possible_value_full(FWUPD_BIOS_SETTING(setting), "False", "0");
	fwupd_bios_setting_add_possible_value_full(FWUPD_BIOS_SETTING(setting), "True", "1");
	fwupd_test_bios_setting_set_value_raw(setting, "1");
	ret = fwupd_bios_setting_setup(FWUPD_BIOS_SETTING(setting), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"True");

	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "False", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"False");
	g_assert_cmpstr(fwupd_test_bios_setting_get_value_raw(setting), ==, "0");

	/* the user can also provide the raw value directly, e.g. "1" instead of "True" */
	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "1", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"True");
	g_assert_cmpstr(fwupd_test_bios_setting_get_value_raw(setting), ==, "1");

	/* unsupported values should fail and leave the current value unchanged */
	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "2", &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)),
			==,
			"True");
	g_assert_cmpstr(fwupd_test_bios_setting_get_value_raw(setting), ==, "1");
}

static void
fwupd_bios_settings_raw_invalid_func(void)
{
	gboolean ret;
	g_autoptr(FwupdTestBiosSetting) setting = fwupd_test_bios_setting_new();
	g_autoptr(GError) error = NULL;

	fwupd_bios_setting_set_id(FWUPD_BIOS_SETTING(setting), "test");
	fwupd_bios_setting_set_kind(FWUPD_BIOS_SETTING(setting),
				    FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	fwupd_bios_setting_add_possible_value_full(FWUPD_BIOS_SETTING(setting), "False", "0");
	fwupd_bios_setting_add_possible_value_full(FWUPD_BIOS_SETTING(setting), "True", "1");
	fwupd_test_bios_setting_set_value_raw(setting, "Dave");
	ret = fwupd_bios_setting_setup(FWUPD_BIOS_SETTING(setting), &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_assert_false(ret);
}

static void
fwupd_bios_settings_func(void)
{
	gboolean ret;
	g_autofree gchar *str1 = NULL;
	g_autofree gchar *str2 = NULL;
	g_autofree gchar *str3 = NULL;
	g_autofree gchar *str4 = NULL;
	g_autofree gchar *json1 = NULL;
	g_autofree gchar *json2 = NULL;
	g_autoptr(FwupdBiosSetting) attr1 = fwupd_bios_setting_new("foo", "/path/to/bar");
	g_autoptr(FwupdBiosSetting) attr2 = fwupd_bios_setting_new(NULL, NULL);
	g_autoptr(FwupdBiosSetting) attr3 = fwupd_bios_setting_new(NULL, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) data1 = NULL;
	g_autoptr(GVariant) data2 = NULL;

	g_assert_cmpstr(fwupd_bios_setting_get_name(attr1), ==, "foo");
	fwupd_bios_setting_set_name(attr1, "UEFISecureBoot");
	g_assert_cmpstr(fwupd_bios_setting_get_name(attr1), ==, "UEFISecureBoot");
	fwupd_bios_setting_set_parent(attr1, "Security");
	g_assert_cmpstr(fwupd_bios_setting_get_parent(attr1), ==, "Security");

	fwupd_bios_setting_set_kind(attr1, FWUPD_BIOS_SETTING_KIND_ENUMERATION);
	g_assert_cmpint(fwupd_bios_setting_get_kind(attr1),
			==,
			FWUPD_BIOS_SETTING_KIND_ENUMERATION);

	fwupd_bios_setting_set_description(attr1, "Controls Secure boot");
	g_assert_cmpstr(fwupd_bios_setting_get_description(attr1), ==, "Controls Secure boot");
	fwupd_bios_setting_set_current_value(attr1, "Disabled");
	g_assert_cmpstr(fwupd_bios_setting_get_current_value(attr1), ==, "Disabled");

	fwupd_bios_setting_add_possible_value(attr1, "Disabled");
	fwupd_bios_setting_add_possible_value(attr1, "Enabled");
	g_assert_true(fwupd_bios_setting_has_possible_value(attr1, "Disabled"));
	g_assert_false(fwupd_bios_setting_has_possible_value(attr1, "NOT_GOING_TO_EXIST"));

	fwupd_bios_setting_set_filename(attr1, "current_value");
	g_assert_cmpstr(fwupd_bios_setting_get_filename(attr1), ==, "current_value");

	fwupd_bios_setting_set_appstream_id(attr1, "org.fwupd.bios.secure-boot");
	g_assert_cmpstr(fwupd_bios_setting_get_appstream_id(attr1),
			==,
			"org.fwupd.bios.secure-boot");
	fwupd_bios_setting_set_icon(attr1, "application-certificate");
	g_assert_cmpstr(fwupd_bios_setting_get_icon(attr1), ==, "application-certificate");

	str1 = fwupd_codec_to_string(FWUPD_CODEC(attr1));
	ret = fu_test_compare_lines(str1,
				    "FwupdBiosSetting:\n"
				    "  Name:                 UEFISecureBoot\n"
				    "  BiosSettingParent:    Security\n"
				    "  AppstreamId:          org.fwupd.bios.secure-boot\n"
				    "  BiosSettingIcon:      application-certificate\n"
				    "  Description:          Controls Secure boot\n"
				    "  Filename:             /path/to/bar\n"
				    "  BiosSettingType:      1\n"
				    "  BiosSettingCurrentValue: Disabled\n"
				    "  BiosSettingFilename:  current_value\n"
				    "  BiosSettingReadOnly:  False\n"
				    "  Flags:                readable|writable\n"
				    "  BiosSettingPossibleValues: Disabled\n"
				    "  BiosSettingPossibleValues: Enabled\n",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* roundtrip GVariant */
	data1 = fwupd_codec_to_variant(FWUPD_CODEC(attr1), FWUPD_CODEC_FLAG_TRUSTED);
	ret = fwupd_codec_from_variant(FWUPD_CODEC(attr2), data1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	str2 = fwupd_codec_to_string(FWUPD_CODEC(attr2));
	ret = fu_test_compare_lines(str2,
				    "FwupdBiosSetting:\n"
				    "  Name:                 UEFISecureBoot\n"
				    "  BiosSettingParent:    Security\n"
				    "  AppstreamId:          org.fwupd.bios.secure-boot\n"
				    "  BiosSettingIcon:      application-certificate\n"
				    "  Description:          Controls Secure boot\n"
				    "  Filename:             /path/to/bar\n"
				    "  BiosSettingType:      1\n"
				    "  BiosSettingCurrentValue: Disabled\n"
				    "  BiosSettingFilename:  current_value\n"
				    "  BiosSettingReadOnly:  False\n"
				    "  Flags:                readable|writable\n"
				    "  BiosSettingPossibleValues: Disabled\n"
				    "  BiosSettingPossibleValues: Enabled\n",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* to JSON */
	json1 = fwupd_codec_to_json_string(FWUPD_CODEC(attr1), FWUPD_CODEC_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_nonnull(json1);
	ret = fu_test_compare_lines(json1,
				    "{\n"
				    "  \"Name\": \"UEFISecureBoot\",\n"
				    "  \"BiosSettingParent\": \"Security\",\n"
				    "  \"Description\": \"Controls Secure boot\",\n"
				    "  \"Filename\": \"/path/to/bar\",\n"
				    "  \"AppstreamId\": \"org.fwupd.bios.secure-boot\",\n"
				    "  \"BiosSettingIcon\": \"application-certificate\",\n"
				    "  \"BiosSettingCurrentValue\": \"Disabled\",\n"
				    "  \"BiosSettingFilename\": \"current_value\",\n"
				    "  \"BiosSettingReadOnly\": false,\n"
				    "  \"Flags\": [\n"
				    "    \"readable\",\n"
				    "    \"writable\"\n"
				    "  ],\n"
				    "  \"BiosSettingType\": 1,\n"
				    "  \"BiosSettingPossibleValues\": [\n"
				    "    \"Disabled\",\n"
				    "    \"Enabled\"\n"
				    "  ]\n"
				    "}",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* from JSON */
	ret = fwupd_codec_from_json_string(FWUPD_CODEC(attr2), json1, &error);
	if (g_error_matches(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED)) {
		g_test_skip(error->message);
		return;
	}
	g_assert_no_error(error);
	g_assert_true(ret);

	str3 = fwupd_codec_to_string(FWUPD_CODEC(attr2));
	ret = fu_test_compare_lines(str3, str1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* make sure we filter CurrentValue if not trusted */
	data2 = fwupd_codec_to_variant(FWUPD_CODEC(attr1), FWUPD_CODEC_FLAG_NONE);
	ret = fwupd_codec_from_variant(FWUPD_CODEC(attr3), data2, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	str4 = fwupd_codec_to_string(FWUPD_CODEC(attr3));
	ret = fu_test_compare_lines(str4,
				    "FwupdBiosSetting:\n"
				    "  Name:                 UEFISecureBoot\n"
				    "  BiosSettingParent:    Security\n"
				    "  AppstreamId:          org.fwupd.bios.secure-boot\n"
				    "  BiosSettingIcon:      application-certificate\n"
				    "  Description:          Controls Secure boot\n"
				    "  Filename:             /path/to/bar\n"
				    "  BiosSettingType:      1\n"
				    "  BiosSettingFilename:  current_value\n"
				    "  BiosSettingReadOnly:  False\n"
				    "  Flags:                readable|writable\n"
				    "  BiosSettingPossibleValues: Disabled\n"
				    "  BiosSettingPossibleValues: Enabled\n",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* convert to JSON */
	json2 = fwupd_codec_to_json_string(FWUPD_CODEC(attr1), FWUPD_CODEC_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_nonnull(json2);
	ret = fu_test_compare_lines(json2,
				    "{\n"
				    "  \"Name\": \"UEFISecureBoot\",\n"
				    "  \"BiosSettingParent\": \"Security\",\n"
				    "  \"Description\": \"Controls Secure boot\",\n"
				    "  \"Filename\": \"/path/to/bar\",\n"
				    "  \"AppstreamId\": \"org.fwupd.bios.secure-boot\",\n"
				    "  \"BiosSettingIcon\": \"application-certificate\",\n"
				    "  \"BiosSettingCurrentValue\": \"Disabled\",\n"
				    "  \"BiosSettingFilename\": \"current_value\",\n"
				    "  \"BiosSettingReadOnly\": false,\n"
				    "  \"Flags\": [\n"
				    "    \"readable\",\n"
				    "    \"writable\"\n"
				    "  ],\n"
				    "  \"BiosSettingType\": 1,\n"
				    "  \"BiosSettingPossibleValues\": [\n"
				    "    \"Disabled\",\n"
				    "    \"Enabled\"\n"
				    "  ]\n"
				    "}",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);
}

static void
fwupd_bios_settings_write_only_func(void)
{
	gboolean ret;
	g_autofree gchar *json = NULL;
	g_autofree gchar *str1 = NULL;
	g_autofree gchar *str2 = NULL;
	g_autoptr(FwupdTestBiosSetting) setting = fwupd_test_bios_setting_new();
	g_autoptr(FwupdBiosSetting) setting_variant = fwupd_bios_setting_new(NULL, NULL);
	g_autoptr(FwupdBiosSetting) setting_json = fwupd_bios_setting_new(NULL, NULL);
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) data = NULL;

	/* defaults to readable and writable */
	g_assert_true(fwupd_bios_setting_has_flag(FWUPD_BIOS_SETTING(setting),
						  FWUPD_BIOS_SETTING_FLAG_READABLE));
	g_assert_true(fwupd_bios_setting_has_flag(FWUPD_BIOS_SETTING(setting),
						  FWUPD_BIOS_SETTING_FLAG_WRITABLE));
	g_assert_false(fwupd_bios_setting_get_read_only(FWUPD_BIOS_SETTING(setting)));

	fwupd_bios_setting_set_id(FWUPD_BIOS_SETTING(setting), "com.amd-wmi-aod.ppt_limit");
	fwupd_bios_setting_set_name(FWUPD_BIOS_SETTING(setting), "ppt_limit");
	fwupd_bios_setting_set_description(FWUPD_BIOS_SETTING(setting), "PPT limit (uW)");
	fwupd_bios_setting_set_kind(FWUPD_BIOS_SETTING(setting), FWUPD_BIOS_SETTING_KIND_INTEGER);
	fwupd_bios_setting_set_lower_bound(FWUPD_BIOS_SETTING(setting), 15000000);
	fwupd_bios_setting_set_upper_bound(FWUPD_BIOS_SETTING(setting), 230000000);
	fwupd_bios_setting_set_scalar_increment(FWUPD_BIOS_SETTING(setting), 1000);
	fwupd_bios_setting_remove_flag(FWUPD_BIOS_SETTING(setting),
				       FWUPD_BIOS_SETTING_FLAG_READABLE);
	g_assert_false(fwupd_bios_setting_has_flag(FWUPD_BIOS_SETTING(setting),
						   FWUPD_BIOS_SETTING_FLAG_READABLE));
	g_assert_true(fwupd_bios_setting_has_flag(FWUPD_BIOS_SETTING(setting),
						  FWUPD_BIOS_SETTING_FLAG_WRITABLE));
	g_assert_false(fwupd_bios_setting_get_read_only(FWUPD_BIOS_SETTING(setting)));

	/* setup succeeds without reading current_value */
	ret = fwupd_bios_setting_setup(FWUPD_BIOS_SETTING(setting), &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_null(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)));

	/* invalid scalar increment is rejected */
	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "15000500", &error);
	g_assert_false(ret);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_SUPPORTED);
	g_clear_error(&error);

	/* writing succeeds, does not cache current_value, and can repeat the same value */
	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "65000000", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_cmpstr(fwupd_test_bios_setting_get_value_raw(setting), ==, "65000000");
	g_assert_null(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)));

	ret = fwupd_bios_setting_write_value(FWUPD_BIOS_SETTING(setting), "65000000", &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_null(fwupd_bios_setting_get_current_value(FWUPD_BIOS_SETTING(setting)));

	/* roundtrip GVariant */
	data = fwupd_codec_to_variant(FWUPD_CODEC(setting), FWUPD_CODEC_FLAG_TRUSTED);
	ret = fwupd_codec_from_variant(FWUPD_CODEC(setting_variant), data, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(
	    fwupd_bios_setting_has_flag(setting_variant, FWUPD_BIOS_SETTING_FLAG_READABLE));
	g_assert_true(
	    fwupd_bios_setting_has_flag(setting_variant, FWUPD_BIOS_SETTING_FLAG_WRITABLE));
	g_assert_null(fwupd_bios_setting_get_current_value(setting_variant));
	str1 = fwupd_codec_to_string(FWUPD_CODEC(setting_variant));
	ret = fu_test_compare_lines(str1,
				    "FwupdBiosSetting:\n"
				    "  Name:                 ppt_limit\n"
				    "  BiosSettingId:        com.amd-wmi-aod.ppt_limit\n"
				    "  Description:          PPT limit (uW)\n"
				    "  BiosSettingType:      2\n"
				    "  BiosSettingReadOnly:  False\n"
				    "  Flags:                writable\n"
				    "  BiosSettingLowerBound: 15000000\n"
				    "  BiosSettingUpperBound: 230000000\n"
				    "  BiosSettingScalarIncrement: 1000\n",
				    &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* roundtrip JSON */
	json = fwupd_codec_to_json_string(FWUPD_CODEC(setting), FWUPD_CODEC_FLAG_NONE, &error);
	g_assert_no_error(error);
	g_assert_nonnull(json);
	ret = fwupd_codec_from_json_string(FWUPD_CODEC(setting_json), json, &error);
	g_assert_no_error(error);
	g_assert_true(ret);
	g_assert_false(fwupd_bios_setting_has_flag(setting_json, FWUPD_BIOS_SETTING_FLAG_READABLE));
	g_assert_true(fwupd_bios_setting_has_flag(setting_json, FWUPD_BIOS_SETTING_FLAG_WRITABLE));
	g_assert_null(fwupd_bios_setting_get_current_value(setting_json));
	str2 = fwupd_codec_to_string(FWUPD_CODEC(setting_json));
	ret = fu_test_compare_lines(str2, str1, &error);
	g_assert_no_error(error);
	g_assert_true(ret);

	/* set_read_only maps onto FWUPD_BIOS_SETTING_FLAG_WRITABLE */
	fwupd_bios_setting_set_read_only(setting_json, TRUE);
	g_assert_true(fwupd_bios_setting_get_read_only(setting_json));
	g_assert_false(fwupd_bios_setting_has_flag(setting_json, FWUPD_BIOS_SETTING_FLAG_WRITABLE));
	fwupd_bios_setting_set_read_only(setting_json, FALSE);
	g_assert_false(fwupd_bios_setting_get_read_only(setting_json));
	g_assert_true(fwupd_bios_setting_has_flag(setting_json, FWUPD_BIOS_SETTING_FLAG_WRITABLE));
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/bios-settings", fwupd_bios_settings_func);
	g_test_add_func("/fwupd/bios-settings/raw", fwupd_bios_settings_raw_func);
	g_test_add_func("/fwupd/bios-settings/raw/mapped", fwupd_bios_settings_raw_mapped_func);
	g_test_add_func("/fwupd/bios-settings/raw/invalid", fwupd_bios_settings_raw_invalid_func);
	g_test_add_func("/fwupd/bios-settings/write-only", fwupd_bios_settings_write_only_func);
	return g_test_run();
}
