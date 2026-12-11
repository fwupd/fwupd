/*
 * Copyright 2017 Richard Hughes <richard@hughsie.com>
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "config.h"

#ifdef HAVE_UTSNAME_H
#include <sys/utsname.h>
#endif

#include <fwupdplugin.h>

static void
fu_kernel_cmdline_func(void)
{
	const gchar *buf = "key=val foo bar=\"baz baz baz\" tail\n";
	g_autoptr(GHashTable) hash = NULL;

	hash = fu_kernel_parse_cmdline(buf, strlen(buf));
	g_assert_nonnull(hash);
	g_assert_true(g_hash_table_contains(hash, "key"));
	g_assert_cmpstr(g_hash_table_lookup(hash, "key"), ==, "val");
	g_assert_true(g_hash_table_contains(hash, "foo"));
	g_assert_cmpstr(g_hash_table_lookup(hash, "foo"), ==, NULL);
	g_assert_true(g_hash_table_contains(hash, "bar"));
	g_assert_cmpstr(g_hash_table_lookup(hash, "bar"), ==, "baz baz baz");
	g_assert_true(g_hash_table_contains(hash, "tail"));
	g_assert_false(g_hash_table_contains(hash, ""));
}

static void
fu_kernel_cmdline_whitespace_func(void)
{
	const gchar *buf1 = "a=1  b=2 \n";
	const gchar *buf2 = " BOOT_IMAGE=/vmlinuz  root=UUID=1234-ABCD ro  iommu=pt \n";
	g_autoptr(GHashTable) hash1 = NULL;
	g_autoptr(GHashTable) hash2 = NULL;

	/* a doubled space and a space before the final newline */
	hash1 = fu_kernel_parse_cmdline(buf1, strlen(buf1));
	g_assert_nonnull(hash1);
	g_assert_true(g_hash_table_contains(hash1, "a"));
	g_assert_cmpstr(g_hash_table_lookup(hash1, "a"), ==, "1");
	g_assert_true(g_hash_table_contains(hash1, "b"));
	g_assert_cmpstr(g_hash_table_lookup(hash1, "b"), ==, "2");
	g_assert_cmpuint(g_hash_table_size(hash1), ==, 2);

	/* also a leading space, as found on a real command line */
	hash2 = fu_kernel_parse_cmdline(buf2, strlen(buf2));
	g_assert_nonnull(hash2);
	g_assert_true(g_hash_table_contains(hash2, "BOOT_IMAGE"));
	g_assert_cmpstr(g_hash_table_lookup(hash2, "BOOT_IMAGE"), ==, "/vmlinuz");
	g_assert_true(g_hash_table_contains(hash2, "root"));
	g_assert_cmpstr(g_hash_table_lookup(hash2, "root"), ==, "UUID=1234-ABCD");
	g_assert_true(g_hash_table_contains(hash2, "ro"));
	g_assert_cmpstr(g_hash_table_lookup(hash2, "ro"), ==, NULL);
	g_assert_true(g_hash_table_contains(hash2, "iommu"));
	g_assert_cmpstr(g_hash_table_lookup(hash2, "iommu"), ==, "pt");
	g_assert_cmpuint(g_hash_table_size(hash2), ==, 4);
}

static void
fu_kernel_config_func(void)
{
	const gchar *buf = "CONFIG_LOCK_DOWN_KERNEL_FORCE_NONE=y\n\n"
			   "# CONFIG_LOCK_DOWN_KERNEL_FORCE_INTEGRITY is not set\n";
	g_autoptr(GHashTable) hash = NULL;
	g_autoptr(GError) error = NULL;

	hash = fu_kernel_parse_config(buf, strlen(buf), &error);
	g_assert_no_error(error);
	g_assert_nonnull(hash);
	g_assert_true(g_hash_table_contains(hash, "CONFIG_LOCK_DOWN_KERNEL_FORCE_NONE"));
	g_assert_cmpstr(g_hash_table_lookup(hash, "CONFIG_LOCK_DOWN_KERNEL_FORCE_NONE"), ==, "y");
	g_assert_false(g_hash_table_contains(hash, "CONFIG_LOCK_DOWN_KERNEL_FORCE_INTEGRITY"));
}

static void
fu_kernel_get_config_func(void)
{
#ifdef HAVE_UTSNAME_H
	const gchar *buf = "CONFIG_EFI=y\n"
			   "# CONFIG_EFI_STUB is not set\n"
			   "CONFIG_MODULES=y\n";
	g_autofree gchar *config_fn = NULL;
	g_autoptr(FuPathStore) pstore = fu_path_store_new();
	g_autoptr(FuTemporaryDirectory) tmpdir = NULL;
	g_autoptr(GError) error = NULL;
	g_autoptr(GHashTable) hash = NULL;
	struct utsname name_tmp;

#ifndef __linux__
	g_test_skip("only works on Linux");
	return;
#endif

	memset(&name_tmp, 0, sizeof(struct utsname));
	g_assert_cmpint(uname(&name_tmp), >=, 0);

	tmpdir = fu_temporary_directory_new("kernel", &error);
	g_assert_no_error(error);
	g_assert_nonnull(tmpdir);

	config_fn = g_strdup_printf("%s/config-%s",
				    fu_temporary_directory_get_path(tmpdir),
				    name_tmp.release);
	g_assert_true(g_file_set_contents(config_fn, buf, -1, &error));

	fu_path_store_set_path(pstore, FU_PATH_KIND_PROCFS, "/nonexistent");
	fu_path_store_set_path(pstore,
			       FU_PATH_KIND_HOSTFS_BOOT,
			       fu_temporary_directory_get_path(tmpdir));

	hash = fu_kernel_get_config(pstore, &error);
	g_assert_no_error(error);
	g_assert_nonnull(hash);
	g_assert_true(g_hash_table_contains(hash, "CONFIG_EFI"));
	g_assert_cmpstr(g_hash_table_lookup(hash, "CONFIG_EFI"), ==, "y");
	g_assert_true(g_hash_table_contains(hash, "CONFIG_MODULES"));
	g_assert_false(g_hash_table_contains(hash, "CONFIG_EFI_STUB"));
#endif
}

static void
fu_kernel_get_config_notfound_func(void)
{
	g_autoptr(FuPathStore) pstore = fu_path_store_new();
	g_autoptr(GError) error = NULL;
	g_autoptr(GHashTable) hash = NULL;

#ifndef __linux__
	g_test_skip("only works on Linux");
	return;
#endif

	fu_path_store_set_path(pstore, FU_PATH_KIND_PROCFS, "/nonexistent");
	fu_path_store_set_path(pstore, FU_PATH_KIND_HOSTFS_BOOT, "/nonexistent");

	hash = fu_kernel_get_config(pstore, &error);
	g_assert_null(hash);
	g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
}

static void
fu_kernel_lockdown_func(void)
{
	gboolean ret;
	g_autofree gchar *locked_dir = NULL;
	g_autofree gchar *none_dir = NULL;
	g_autofree gchar *old_kernel_dir = NULL;
	g_autoptr(FuPathStore) pstore = fu_path_store_new();

#ifndef __linux__
	g_test_skip("only works on Linux");
	return;
#endif

	old_kernel_dir = g_test_build_filename(G_TEST_DIST, "tests", "lockdown", NULL);
	fu_path_store_set_path(pstore, FU_PATH_KIND_SYSFSDIR_SECURITY, old_kernel_dir);
	ret = fu_kernel_locked_down(pstore);
	g_assert_false(ret);

	locked_dir = g_test_build_filename(G_TEST_DIST, "tests", "lockdown", "locked", NULL);
	fu_path_store_set_path(pstore, FU_PATH_KIND_SYSFSDIR_SECURITY, locked_dir);
	ret = fu_kernel_locked_down(pstore);
	g_assert_true(ret);

	none_dir = g_test_build_filename(G_TEST_DIST, "tests", "lockdown", "none", NULL);
	fu_path_store_set_path(pstore, FU_PATH_KIND_SYSFSDIR_SECURITY, none_dir);
	ret = fu_kernel_locked_down(pstore);
	g_assert_false(ret);
}

static void
fu_kernel_add_cmdline_arg_no_grubby_func(void)
{
	gboolean ret;
	g_autoptr(FuPathStore) pstore = fu_path_store_new();
	g_autoptr(GError) error = NULL;

	fu_path_store_add_program_path(pstore, "/nonexistent");
	ret = fu_kernel_add_cmdline_arg(pstore, "iommu=pt", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND);
	g_assert_false(ret);
}

static void
fu_kernel_remove_cmdline_arg_no_grubby_func(void)
{
	gboolean ret;
	g_autoptr(FuPathStore) pstore = fu_path_store_new();
	g_autoptr(GError) error = NULL;

	fu_path_store_add_program_path(pstore, "/nonexistent");
	ret = fu_kernel_remove_cmdline_arg(pstore, "iommu=pt", &error);
	g_assert_error(error, FWUPD_ERROR, FWUPD_ERROR_NOT_FOUND);
	g_assert_false(ret);
}

int
main(int argc, char **argv)
{
	(void)g_setenv("G_TEST_SRCDIR", SRCDIR, FALSE);
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/fwupd/kernel/cmdline", fu_kernel_cmdline_func);
	g_test_add_func("/fwupd/kernel/cmdline/whitespace", fu_kernel_cmdline_whitespace_func);
	g_test_add_func("/fwupd/kernel/config", fu_kernel_config_func);
	g_test_add_func("/fwupd/kernel/get-config", fu_kernel_get_config_func);
	g_test_add_func("/fwupd/kernel/get-config/notfound", fu_kernel_get_config_notfound_func);
	g_test_add_func("/fwupd/kernel/add-cmdline-arg/no-grubby",
			fu_kernel_add_cmdline_arg_no_grubby_func);
	g_test_add_func("/fwupd/kernel/remove-cmdline-arg/no-grubby",
			fu_kernel_remove_cmdline_arg_no_grubby_func);
	g_test_add_func("/fwupd/kernel/lockdown", fu_kernel_lockdown_func);
	return g_test_run();
}
