#!/usr/bin/env python3
#
# The Qubes OS Project, http://www.qubes-os.org
#
# Copyright 2021 Norbert Kaminski <norbert.kaminski@3mdeb.com>
#
# SPDX-License-Identifier: LGPL-2.1-or-later
#

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

FWUPD_QUBES_DIR = "/usr/share/qubes-fwupd"

# Check if script is run by tests and append sys path properly
if __name__ == "__main__":
    sys.path.append(os.path.join(FWUPD_QUBES_DIR, "src"))
else:
    sys.path.append("./src")

try:
    from fwupd_receive_updates import FwupdReceiveUpdates
    from qubes_fwupd_common import EXIT_CODES, create_dirs
    from qubes_fwupd_heads import FwupdHeads
    from qubes_fwupd_update import FwupdUpdate
except ModuleNotFoundError:
    raise ModuleNotFoundError(
        "qubes-fwupd modules not found.  You may need to reinstall package."
    )

FWUPD_DOM0_DIR = "/var/cache/fwupd/qubes"
FWUPD_DOM0_METADATA_DIR = os.path.join(FWUPD_DOM0_DIR, "metadata")
FWUPD_DOM0_UPDATES_DIR = os.path.join(FWUPD_DOM0_DIR, "updates")
FWUPD_DOWNLOAD_PREFIX = "https://fwupd.org/downloads/"
METADATA_URL = "https://fwupd.org/downloads/firmware.xml.xz"
METADATA_URL_JCAT = "https://fwupd.org/downloads/firmware.xml.xz.jcat"

FWUPDMGR = "/bin/fwupdmgr"
FWUPDTOOL = "/bin/fwupdtool"

BIOS_UPDATE_FLAG = os.path.join(FWUPD_DOM0_DIR, "bios_update")
LVFS_TESTING_DOM0_FLAG = os.path.join(FWUPD_DOM0_DIR, "lvfs_testing")

HELP = {
    "Usage": [
        {
            "Command": "qubes-fwupdmgr [OPTION…][FLAG..]",
            "Example": "qubes-fwupdmgr refresh --whonix --url=<url>\n",
        }
    ],
    "Options": [
        {
            "get-devices": "Get all devices that support firmware updates",
            "get-updates": "Get the list of updates for connected hardware",
            "get-remotes": "Get all enabled metadata remotes",
            "refresh": "Refresh metadata from remote server",
            "update": "Update chosen device to latest firmware version",
            "update-heads": "Updates heads firmware to the latest version (EXPERIMENTAL, not fully supported yet)",
            "downgrade": "Downgrade chosen device to chosen firmware version",
            "install": "Install firmware: DEVICE-UUID [VERSION] or --url with --sha",
            "clean": "Delete all cached update files\n",
        }
    ],
    "Flags": [
        {
            "--whonix": "Download firmware updates via Tor",
            "--device": "Specify device for heads update (default - x230)",
            "--url": "Address of the firmware or metadata remote server",
            "--sha": "SHA256 checksum of the firmware archive (required for install)",
            "--allow-older": "Allow installing an older firmware version",
            "--allow-reinstall": "Allow reinstalling the same firmware version",
            "--force": "Force the firmware update even if not required",
            "--ignore-postquantum": "Ignore pkcs7 failures for LVFS CA 2025PQ if at least one other CA signature is verified\n",
        }
    ],
    "Help": [{"-h --help": "Show help options\n"}],
}


class QubesFwupdmgr(FwupdHeads, FwupdUpdate, FwupdReceiveUpdates):
    def _download_metadata(
        self, whonix=False, metadata_url=None, ignore_postquantum=False
    ):
        """Initialize downloading metadata files.

        Keywords arguments:
        whonix -- Flag enforces downloading the metadata updates via Tor
        metadata_url -- Download metadata from the custom url
        """
        if not metadata_url:
            raise ValueError("missing metadata URL")
        self.download_metadata(whonix=whonix, metadata_url=metadata_url)
        self.handle_metadata_update(
            self.updatevm,
            metadata_url=metadata_url,
            ignore_postquantum=ignore_postquantum,
        )
        if not os.path.exists(self.metadata_file):
            raise FileNotFoundError("Metadata file does not exist")

    def get_remotes(self):
        """Get metadata URLs for all enabled remotes"""

        if hasattr(self, "_remotes_cache"):
            return self._remotes_cache

        remotes_json = subprocess.check_output(
            [
                FWUPDMGR,
                "get-remotes",
                "--json",
            ]
        ).decode()
        remotes_list = json.loads(remotes_json)["Remotes"]
        remotes = {}
        for remote in remotes_list:
            name = remote["Id"]
            # fwupd 2.x emits "Enabled": true (bool), older versions used "true" (str)
            if remote.get("Enabled", True) not in (True, "true"):
                continue
            # skip local - for metadata refresh, we only care about those
            # actually needing refreshing
            if remote.get("Kind") != "download":
                continue
            assert "MetadataUri" in remote
            remotes[name] = remote["MetadataUri"]

        self._remotes_cache = remotes
        return self._remotes_cache

    def refresh_metadata(
        self,
        whonix=False,
        metadata_url=None,
        remote_name=None,
        ignore_postquantum=False,
    ):
        """Updates metadata with downloaded files.

        Keyword arguments:
        whonix -- Flag enforces downloading the metadata updates via Tor
        metadata_url -- Use custom metadata from the url
        remote_name -- Set refreshed metadata to this remote
        """
        if not metadata_url:
            if remote_name:
                metadata_url = self.get_remotes()[remote_name]
            else:
                raise ValueError("missing metadata URL")
        metadata_name = os.path.basename(metadata_url)
        self.metadata_file = os.path.join(FWUPD_DOM0_METADATA_DIR, metadata_name)
        self.metadata_file_jcat = self.metadata_file + ".jcat"
        if not remote_name:
            if "testing" in metadata_url:
                remote_name = "lvfs-testing"
            else:
                remote_name = "lvfs"
        self._download_metadata(
            whonix=whonix,
            metadata_url=metadata_url,
            ignore_postquantum=ignore_postquantum,
        )
        cmd_refresh = [
            FWUPDMGR,
            "refresh",
            self.metadata_file,
            self.metadata_file_jcat,
            remote_name,
        ]
        p = subprocess.Popen(cmd_refresh, stdout=subprocess.PIPE)
        output = p.communicate()[0].decode()
        print(output)
        if p.returncode != 0:
            raise RuntimeError("fwupd-qubes: Refresh failed")
        if "Successfully refreshed metadata manually" not in output:
            raise RuntimeError(
                f"Manual metadata refresh failed: {output.strip() or '(no output)'}"
            )

    def refresh_metadata_all(self, whonix=False, ignore_postquantum=False):
        """Refresh metadata for all 'download' remotes

        Keyword arguments:
        whonix -- Flag enforces downloading the metadata updates via Tor
        """
        for name, url in self.get_remotes().items():
            try:
                self.refresh_metadata(
                    whonix=whonix,
                    remote_name=name,
                    metadata_url=url,
                    ignore_postquantum=ignore_postquantum,
                )
            except Exception as e:  # noqa: BLE001 - catch-all to continue refreshing other remotes
                print(f"Failed to refresh remote '{name}': {e}")

    def _get_dom0_updates(self, allow_older=False, allow_reinstall=False):
        """Gathers information about available updates."""
        cmd_get_dom0_updates = [FWUPDMGR]
        if allow_older:
            cmd_get_dom0_updates.append("--allow-older")
        if allow_reinstall:
            cmd_get_dom0_updates.append("--allow-reinstall")
        cmd_get_dom0_updates += ["--json", "get-updates"]
        p = subprocess.Popen(cmd_get_dom0_updates, stdout=subprocess.PIPE)
        self.dom0_updates_info = p.communicate()[0].decode()
        if p.returncode != 0 and p.returncode != 2:
            raise RuntimeError("fwupd-qubes: Getting available updates failed")

    def _parse_dom0_updates_info(self, updates_info):
        """Creates dictionary and list with information about updates.

        Keywords argument:
        updates_info - gathered update information
        """
        self.dom0_updates_info_dict = json.loads(updates_info)
        self.dom0_updates_list = [
            {
                "Name": device["Name"],
                "Version": device["Version"],
                "VersionFormat": device.get("VersionFormat"),
                "Releases": [
                    {
                        "Version": update["Version"],
                        "Url": update["Uri"],
                        "Checksum": update["Checksum"][-1],
                        "Description": update["Description"],
                    }
                    for update in device["Releases"]
                ],
            }
            for device in self.dom0_updates_info_dict["Devices"]
        ]

    def _download_firmware_updates(self, url, sha, whonix=False):
        """Initializes downloading firmware update archive.

        Keywords arguments:
        url -- url path to the firmware update archive
        sha -- SHA256 checksum of the firmware update archive
        whonix -- Flag enforces downloading the updates via Tor
        """
        self.cached = False
        self.download_firmware_updates(url, sha, whonix=whonix)
        if not self.cached:
            self.handle_fw_update(self.updatevm, sha, self.arch_name)
        if not os.path.exists(self.arch_path):
            raise FileNotFoundError("Firmware update files do not exist")

    def _user_input(self, updates_list, downgrade=False):
        """UI for update process.

        Keywords arguments:
        updates_dict - list of updates for specified device
        downgrade -- downgrade flag
        """
        decorator = "======================================================"
        if len(updates_list) == 0:
            print("No updates available.")
            return -EXIT_CODES["NOTHING_TO_DO"]
        if downgrade:
            print("Available downgrades:")
        else:
            print("Available updates:")
        self._updates_crawler(updates_list)

        while True:
            try:
                print("If you want to abandon process press 'N'.")
                choice = input("Otherwise choose a device number: ")
                if choice == "N" or choice == "n":
                    return -EXIT_CODES["NOTHING_TO_DO"]
                device_num = int(choice) - 1
                if 0 <= device_num < len(updates_list):
                    if not downgrade:
                        return device_num
                    break
                else:
                    raise ValueError()
            except ValueError:
                print("Invalid choice.")

        if downgrade:
            while True:
                try:
                    releases = updates_list[device_num]["Releases"]
                    for i, fw_dngd in enumerate(releases):
                        print(decorator)
                        print(
                            f"  {i + 1}. Firmware downgrade version:"
                            f"\t {fw_dngd['Version']}"
                        )
                        description = fw_dngd["Description"].replace("<p>", "")
                        description = description.replace("<li>", "")
                        description = description.replace("<ul>", "")
                        description = description.replace("</ul>", "")
                        description = description.replace("</p>", "\n   ")
                        description = description.replace("</li>", "\n   ")
                        print(f"   Description:{description}")
                    print("If you want to abandon downgrade process press N.")
                    choice = input("Otherwise choose downgrade number: ")
                    if choice == "N" or choice == "n":
                        return -EXIT_CODES["NOTHING_TO_DO"]
                    downgrade_num = int(choice) - 1
                    if 0 <= downgrade_num < len(releases):
                        return device_num, downgrade_num
                    else:
                        raise ValueError()
                except ValueError:
                    print("Invalid choice.")

    def _compare_versions(self, version_a, version_b, version_format=None):
        """Compares two firmware versions using `fwupdtool vercmp`. This supports all of the version number formats in https://fwupd.org/lvfs/docs/metainfo/version

        Keywords arguments:
        version_a -- first version specifier, e.g. "1.2.3"
        version_b -- second version specifier, e.g. "1.2.4"
        version_format -- device version format, e.g. "triplet" or "hex", none to auto-detect

        Returns -1 if version_a is before version_b, 1 if after,
        and 0 if equal.
        """
        for version in (version_a, version_b):
            if not isinstance(version, str) or version.strip() == "":
                raise ValueError(f"empty version specifier: {version!r}")
            if version.startswith("-") or "\n" in version or "\r" in version:
                # fwupdtool would read these as options, or as extra output
                raise ValueError(f"unsupported version specifier: {version!r}")

        # a None or "unknown" version format means auto-detect, so just leave off the third parameter if so
        p = subprocess.run(
            [FWUPDTOOL, "vercmp", version_a, version_b]
            + ([] if version_format in (None, "unknown") else [version_format]),
            capture_output=True,
            check=False,
        )
        if p.returncode != 0:
            raise RuntimeError(
                f"fwupd-qubes: Comparing {version_a!r} with {version_b!r} failed: {p.stderr.decode(errors='replace').strip()}"
            )
        # fwupdtool outputs "VERSION1 <op> VERSION2"
        output = p.stdout.decode(errors="replace")
        for line in output.splitlines():
            match = re.fullmatch(
                f"{re.escape(version_a)} (<|==|>) {re.escape(version_b)}", line
            )
            if match:
                return {"<": -1, "==": 0, ">": 1}[match.group(1)]
        raise RuntimeError(
            f"fwupd-qubes: invalid `fwupdtool vercmp` output: {output.strip()!r}"
        )

    def _parse_parameters(self, updates_list, choice):
        """Parses device name, url, version and SHA256 checksum of the file list.

        Keywords arguments:
        updates_list - list of updates for dom0
        choice -- number of device to be updated
        """
        self.name = updates_list[choice]["Name"]
        self.version_format = updates_list[choice].get("VersionFormat")
        self.version = updates_list[choice]["Releases"][0]["Version"]
        for ver_check in updates_list[choice]["Releases"]:
            if (
                self._compare_versions(
                    ver_check["Version"], self.version, self.version_format
                )
                >= 0
            ):
                self.version = ver_check["Version"]
                self.url = ver_check["Url"]
                self.sha = ver_check["Checksum"]

    def _read_dmi(self):
        """Reads BIOS information from DMI."""
        cmd_dmidecode_version = ["dmidecode", "-s", "bios-version"]
        p = subprocess.Popen(cmd_dmidecode_version, stdout=subprocess.PIPE)
        p.wait()
        self.dmi_version = p.communicate()[0].decode()
        cmd_dmidecode = ["dmidecode", "-t", "bios"]
        p = subprocess.Popen(cmd_dmidecode, stdout=subprocess.PIPE)
        p.wait()
        if p.returncode != 0:
            raise RuntimeError("dmidecode: Reading DMI failed")
        return p.communicate()[0].decode()

    def _verify_dmi(self, arch_path, version, downgrade=False, version_format=None):
        """Verifies DMI tables for BIOS updates.

        Keywords arguments:
        arch_path -- absolute path of the update archive
        version -- version of the update
        downgrade -- downgrade flag
        version_format -- version format of the device being updated
        """
        dmi_info = self._read_dmi()
        with tempfile.TemporaryDirectory() as tmpdir:
            cmd_extract = ["gcab", "-x", f"--directory={tmpdir}", "--", arch_path]
            p = subprocess.Popen(cmd_extract, stdout=subprocess.PIPE)
            p.communicate()
            if p.returncode != 0:
                raise RuntimeError(f"gcab: Error while extracting {arch_path}.")
            path_metainfo = os.path.join(tmpdir, "firmware.metainfo.xml")
            tree = ET.parse(path_metainfo)
        root = tree.getroot()
        vendor = root.find("developer_name").text
        if vendor is None:
            raise ValueError("No vendor information in firmware metainfo.")
        if vendor not in dmi_info:
            raise ValueError("Wrong firmware provider.")
        if (
            not downgrade
            and self._compare_versions(version, self.dmi_version, version_format) <= 0
        ):
            raise ValueError(f"{version} < {self.dmi_version} Downgrade not allowed")

    def _get_dom0_devices(self):
        """Gathers information about devices connected in dom0."""
        cmd_get_dom0_devices = [FWUPDMGR, "--json", "get-devices"]
        p = subprocess.Popen(cmd_get_dom0_devices, stdout=subprocess.PIPE)
        self.dom0_devices_info = p.communicate()[0].decode()
        if p.returncode != 0:
            raise RuntimeError("fwupd-qubes: Getting devices info failed")

    def update_firmware(
        self, whonix=False, allow_older=False, allow_reinstall=False, force=False
    ):
        """Updates firmware of the specified device.

        Keyword arguments:
        whonix -- Flag enforces downloading the metadata updates via Tor
        allow_older - allow installing an older firmware version
        allow_reinstall - allow reinstalling the same firmware version
        force - force installation even when not required
        """
        self._get_dom0_updates(allow_older=allow_older, allow_reinstall=allow_reinstall)
        self._parse_dom0_updates_info(self.dom0_updates_info)
        self._get_dom0_updates_string_based(
            allow_older=allow_older, allow_reinstall=allow_reinstall
        )
        updates_list = self.dom0_updates_list
        ret_input = self._user_input(updates_list)
        if ret_input == -EXIT_CODES["NOTHING_TO_DO"]:
            sys.exit(EXIT_CODES["NOTHING_TO_DO"])
        choice = ret_input
        self._parse_parameters(updates_list, choice)
        self._download_firmware_updates(self.url, self.sha, whonix=whonix)
        if self.name == "System Firmware":
            Path(BIOS_UPDATE_FLAG).touch(mode=0o644, exist_ok=True)
            self._verify_dmi(
                self.arch_path, self.version, version_format=self.version_format
            )
        self._install_dom0_firmware(
            self.arch_path,
            allow_older=allow_older,
            allow_reinstall=allow_reinstall,
            force=force,
        )

    def _parse_downgrades(self, device_list):
        """Parses information about possible downgrades.

        Keywords argument:
        device_list -- list of connected devices
        """
        downgrades = []
        if "No detected devices" in device_list:
            return downgrades
        dom0_devices_info_dict = json.loads(device_list)
        for device in dom0_devices_info_dict["Devices"]:
            if "Releases" in device:
                try:
                    version = device["Version"]
                except KeyError:
                    continue
                version_format = device.get("VersionFormat")
                downgrades.append(
                    {
                        "Name": device["Name"],
                        "Version": device["Version"],
                        "VersionFormat": version_format,
                        "Releases": [
                            {
                                "Version": downgrade["Version"],
                                "Description": downgrade["Description"],
                                "Url": downgrade["Uri"],
                                "Checksum": downgrade["Checksum"][-1],
                            }
                            for downgrade in device["Releases"]
                            if self._compare_versions(
                                downgrade["Version"], version, version_format
                            )
                            < 0
                        ],
                    }
                )
        return downgrades

    def _install_dom0_firmware_downgrade(self, arch_path):
        """Installs firmware downgrade for specified device.

        Keywords arguments:
        arch_path - absolute path to firmware downgrade archive
        """
        cmd_install = [FWUPDMGR, "--allow-older", "install", arch_path]
        p = subprocess.Popen(cmd_install)
        p.wait()
        if p.returncode != 0:
            raise RuntimeError("fwupd-qubes: Firmware downgrade failed")

    def _install_dom0_firmware(
        self, arch_path, allow_older=False, allow_reinstall=False, force=False
    ):
        """Installs firmware archive with optional install flags.

        Keywords arguments:
        arch_path - absolute path to firmware archive
        allow_older - pass --allow-older to fwupdmgr
        allow_reinstall - pass --allow-reinstall to fwupdmgr
        force - pass --force to fwupdmgr
        """
        cmd_install = [FWUPDMGR]
        if allow_older:
            cmd_install.append("--allow-older")
        if allow_reinstall:
            cmd_install.append("--allow-reinstall")
        if force:
            cmd_install.append("--force")
        cmd_install += ["install", arch_path]
        p = subprocess.Popen(cmd_install)
        p.wait()
        if p.returncode != 0:
            raise RuntimeError(
                f"fwupd-qubes: Firmware install failed (fwupdmgr exit {p.returncode})"
            )

    def _find_device_release(
        self, device_id, version=None, allow_older=False, allow_reinstall=False
    ):
        """Look up firmware URL and SHA for a device by ID.

        Keywords arguments:
        device_id - DeviceId to identify the device
        version - exact firmware version to install, omit for best available
        allow_older - accept releases with a version older than current
        allow_reinstall - accept a release at the same version as current
        """
        self._get_dom0_devices()
        devices_dict = json.loads(self.dom0_devices_info)

        target_device = None
        for device in devices_dict.get("Devices", []):
            if device.get("DeviceId") == device_id:
                target_device = device
                break
        if target_device is None:
            raise KeyError(f"Device '{device_id}' not found")

        current = target_device.get("Version", "0")
        releases = target_device.get("Releases", [])

        stderr = ""
        if not releases:
            releases, stderr = self._fwupd_get_releases(
                device_id, allow_older, allow_reinstall
            )
        if not releases:
            detail = f"\n  fwupdmgr: {stderr}" if stderr else ""
            raise RuntimeError(
                f"No releases available for device '{device_id}'.{detail}\n"
                "  Try: sudo qubes-fwupdmgr refresh"
            )

        if version is not None:
            match = next((r for r in releases if r.get("Version") == version), None)
            if match is None:
                raise KeyError(
                    f"Version '{version}' not found for device '{device_id}'"
                )
            uri = self._release_uri(match)
            if not uri:
                raise RuntimeError(
                    f"Release '{version}' for device '{device_id}' has no download URL"
                )
            return uri, match["Checksum"][-1]

        current = target_device.get("Version", "0")
        version_format = target_device.get("VersionFormat")
        candidates = [
            r
            for r in releases
            if self._release_eligible(
                r.get("Version"), current, allow_older, allow_reinstall, version_format
            )
        ]
        if not candidates:
            raise RuntimeError(f"No eligible release found for device '{device_id}'")
        best = candidates[0]
        for candidate in candidates[1:]:
            if (
                self._compare_versions(
                    candidate["Version"], best["Version"], version_format
                )
                > 0
            ):
                best = candidate
        uri = self._release_uri(best)
        if not uri:
            raise RuntimeError(
                f"Best release for device '{device_id}' has no download URL"
            )
        return uri, best["Checksum"][-1]

    def install_firmware(
        self,
        device_id=None,
        version=None,
        url=None,
        sha=None,
        allow_older=False,
        allow_reinstall=False,
        force=False,
        whonix=False,
    ):
        """Downloads and installs firmware for a device or from a direct URL.

        Keyword arguments:
        device_id - DeviceId or GUID to identify the target device
        version - specific firmware version to install (used with device_id)
        url - direct LVFS URL of the firmware cabinet (alternative to device_id)
        sha - SHA256 checksum matching url
        allow_older - allow installing an older firmware version
        allow_reinstall - allow reinstalling the same firmware version
        force - force installation even when not required
        whonix - route download through sys-whonix (Tor)
        """
        if device_id is not None:
            url, sha = self._find_device_release(
                device_id,
                version=version,
                allow_older=allow_older,
                allow_reinstall=allow_reinstall,
            )
        elif not (url and sha):
            raise ValueError("install requires a device UUID or --url and --sha")
        self._download_firmware_updates(url, sha, whonix=whonix)
        self._install_dom0_firmware(
            self.arch_path,
            allow_older=allow_older,
            allow_reinstall=allow_reinstall,
            force=force,
        )

    def downgrade_firmware(self, whonix=False):
        """Downgrades firmware of the specified device.

        Keyword arguments:
        whonix -- Flag enforces downloading the metadata updates via Tor
        """
        self._get_dom0_devices()
        dom0_downgrades = self._parse_downgrades(self.dom0_devices_info)
        ret_input = self._user_input(dom0_downgrades, downgrade=True)
        if ret_input == -EXIT_CODES["NOTHING_TO_DO"]:
            sys.exit(EXIT_CODES["NOTHING_TO_DO"])
        device_choice, downgrade_choice = ret_input
        downgrade = dom0_downgrades[device_choice]
        releases = downgrade["Releases"]
        downgrade_url = releases[downgrade_choice]["Url"]
        downgrade_sha = releases[downgrade_choice]["Checksum"]
        self._download_firmware_updates(downgrade_url, downgrade_sha, whonix=whonix)
        if downgrade["Name"] == "System Firmware":
            Path(BIOS_UPDATE_FLAG).touch(mode=0o644, exist_ok=True)
            self._verify_dmi(
                self.arch_path,
                downgrade["Version"],
                downgrade=True,
                version_format=downgrade.get("VersionFormat"),
            )
        self._install_dom0_firmware_downgrade(self.arch_path)

    def _output_crawler(self, updev_dict, level, help_f=False):
        """Prints device and updates information as a tree.

        Keywords arguments:
        updev_dict -- update/device information dictionary
        level -- level of the tree
        """

        def _tabs(key_word):
            return key_word + "\t" * (4 - int(len(key_word) / 8))

        decorator = "==================================="
        print(2 * decorator)
        for updev_key in updev_dict:
            style = "\t" * level
            output = style + _tabs(updev_key + ":")
            if len(updev_key) > 20:
                continue
            if updev_key == "Icons":
                continue
            if updev_key == "Releases":
                continue
            if updev_key == "Name":
                print(style + updev_dict["Name"])
                print(2 * decorator)
                continue
            if isinstance(updev_dict[updev_key], str):
                print(output + updev_dict[updev_key])
            elif isinstance(updev_dict[updev_key], int):
                print(output + str(updev_dict[updev_key]))
            elif isinstance(updev_dict[updev_key][0], str):
                for i, data in enumerate(updev_dict[updev_key]):
                    if i == 0:
                        print(output + "\u00b7" + data)
                        continue
                    print(style + _tabs(" ") + "\u00b7" + data)
            elif isinstance(updev_dict[updev_key][0], dict):
                if level == 0 and help_f is True:
                    print(output)
                else:
                    if level == 0:
                        print(f"Dom0 {output}")

                for nested_dict in updev_dict[updev_key]:
                    self._output_crawler(nested_dict, level + 1)

    def _updates_crawler(self, updates_list, prefix=0):
        """Prints updates information for dom0

        Keywords arguments:
        updates_list -- list of devices updates
        prefix -- device number prefix
        """
        available_updates = False
        decorator = "======================================================"
        print(decorator)
        print("Dom0 updates:")
        print(decorator)
        if len(updates_list) == 0:
            print("No updates available.")
            return EXIT_CODES["NOTHING_TO_DO"]
        else:
            for i, device in enumerate(updates_list):
                if len(device["Releases"]) == 0:
                    continue
                if not available_updates:
                    print("Available updates:")
                    print(decorator)
                print("^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^")
                print(f"{i + 1 + prefix}. Device: {device['Name']}")
                print(f"   Current firmware version:\t {device['Version']}")
                for update in device["Releases"]:
                    print(decorator)
                    print(f"   Firmware update version:\t {update['Version']}")
                    print(f"   URL:\t {update['Url']}")
                    print(f"   SHA256 checksum:\t {update['Checksum']}")
                    description = update["Description"].replace("<p>", "")
                    description = description.replace("<li>", "")
                    description = description.replace("<ul>", "")
                    description = description.replace("</ul>", "")
                    description = description.replace("</p>", "\n\t")
                    description = description.replace("</li>", "\n\t")
                    print(f"   Description: {description}")
                print(decorator)
                available_updates = True
            if not available_updates:
                print("No updates available.")
                return EXIT_CODES["NOTHING_TO_DO"]

    def get_devices_qubes(self):
        """Gathers and prints devices information."""
        self._get_dom0_devices()
        dom0_devices_info_dict = json.loads(self.dom0_devices_info)
        self._output_crawler(dom0_devices_info_dict, 0)

    def get_remotes_qubes(self):
        """Prints enabled download remotes and their metadata URIs."""
        remotes = self.get_remotes()
        if not remotes:
            print("No enabled download remotes found.")
            return
        decorator = "======================================================"
        print(decorator)
        print("Enabled remotes:")
        print(decorator)
        for name, uri in remotes.items():
            print(f"  {name}: {uri}")

    def get_updates_qubes(self, allow_older=False, allow_reinstall=False):
        """Gathers and prints updates information."""
        self._get_dom0_updates(allow_older=allow_older, allow_reinstall=allow_reinstall)
        self._parse_dom0_updates_info(self.dom0_updates_info)
        self._get_dom0_updates_string_based(
            allow_older=allow_older, allow_reinstall=allow_reinstall
        )
        self._updates_crawler(self.dom0_updates_list)

    def _get_dom0_updates_string_based(self, allow_older=False, allow_reinstall=False):
        devices_with_releases = sum(1 for d in self.dom0_updates_list if d["Releases"])
        if devices_with_releases == 0:
            self.dom0_updates_list = self._string_based_updates(
                allow_older=allow_older,
                allow_reinstall=allow_reinstall,
            )

    def help(self):
        """Prints help information"""
        self._output_crawler(HELP, 0, help_f=True)

    def trusted_cleanup(self):
        """Deletes trusted directory."""
        trusted_path = os.path.join(FWUPD_DOM0_UPDATES_DIR, "trusted.cab")
        if os.path.exists(trusted_path):
            os.remove(trusted_path)
            shutil.rmtree(trusted_path.replace(".cab", ""))

    def refresh_metadata_after_bios_update(self):
        """Refreshes metadata after bios update"""
        if os.path.exists(BIOS_UPDATE_FLAG):
            print("BIOS was updated. Refreshing metadata...")
            if "--whonix" in sys.argv:
                self.refresh_metadata_all(whonix=True)
            else:
                self.refresh_metadata_all()
            os.remove(BIOS_UPDATE_FLAG)

    def heads_update(
        self, device=None, whonix=False, metadata_url=None, ignore_postquantum=False
    ):
        """
        Updates heads firmware

        Keyword arguments:
        device -- Model of the updated device
        whonix -- Flag enforces downloading the metadata updates via Tor
        metadata_url -- Use custom metadata from the url
        """
        if not metadata_url:
            metadata_url = METADATA_URL
        metadata_name = os.path.basename(metadata_url)
        self.metadata_file = os.path.join(FWUPD_DOM0_METADATA_DIR, metadata_name)
        self._get_hwids()
        if device is None:
            device = self._get_hwid_device()
        self._download_metadata(
            whonix=whonix,
            metadata_url=metadata_url,
            ignore_postquantum=ignore_postquantum,
        )
        self._parse_metadata(self.metadata_file)
        if self._gather_firmware_version() == EXIT_CODES["NOTHING_TO_DO"]:
            return EXIT_CODES["NOTHING_TO_DO"]
        if self._parse_heads_updates(device) == EXIT_CODES["NOTHING_TO_DO"]:
            return EXIT_CODES["NOTHING_TO_DO"]
        self._download_firmware_updates(
            self.heads_update_url, self.heads_update_sha, whonix=whonix
        )
        return_code = self._copy_heads_firmware(self.arch_path)
        if return_code == EXIT_CODES["NOTHING_TO_DO"]:
            sys.exit(EXIT_CODES["NOTHING_TO_DO"])
        elif return_code == EXIT_CODES["SUCCESS"]:
            print()
            while True:
                try:
                    print("An update requires a reboot to complete.")
                    choice = input("Do you want to restart now? (Y|N)\n")
                    if choice == "N" or choice == "n":
                        return EXIT_CODES["SUCCESS"]
                    elif choice == "Y" or choice == "y":
                        print("Rebooting...")
                        os.system("reboot")
                    else:
                        raise ValueError()
                except ValueError:
                    print("Invalid choice.")
        else:
            raise RuntimeError("Copying heads update failed!!")

    def validate_dom0_dirs(self):
        """Validates and creates directories"""
        if not os.path.exists(FWUPD_DOM0_DIR):
            create_dirs(FWUPD_DOM0_DIR)
        if os.path.exists(FWUPD_DOM0_METADATA_DIR):
            shutil.rmtree(FWUPD_DOM0_METADATA_DIR)
            create_dirs(FWUPD_DOM0_METADATA_DIR)
        else:
            create_dirs(FWUPD_DOM0_METADATA_DIR)
        if not os.path.exists(FWUPD_DOM0_UPDATES_DIR):
            create_dirs(FWUPD_DOM0_UPDATES_DIR)

    def _release_uri(self, release):
        """Return the download URL from a release dict.

        Older fwupd emits 'Uri' (string), newer fwupd emits 'Locations' (list).
        """
        uri = release.get("Uri")
        if uri:
            return uri
        locations = release.get("Locations")
        if locations:
            return locations[0]
        return None

    def _string_based_updates(self, allow_older=False, allow_reinstall=False):
        """Fallback update scan using version-string comparison."""
        self._get_dom0_devices()
        devices = json.loads(self.dom0_devices_info).get("Devices", [])

        updates_list = []
        for device in devices:
            if "updatable" not in device.get("Flags", []):
                continue
            dev_id = device.get("DeviceId")
            if not dev_id:
                continue
            dev_ver = device.get("Version", "0")
            version_format = device.get("VersionFormat")

            releases, _ = self._fwupd_get_releases(dev_id, allow_older, allow_reinstall)
            candidates = [
                r
                for r in releases
                if self._release_eligible(
                    r.get("Version"),
                    dev_ver,
                    allow_older,
                    allow_reinstall,
                    version_format,
                )
            ]
            if not candidates:
                continue

            updates_list.append(
                {
                    "Name": device.get("Name", "Unknown"),
                    "Version": dev_ver,
                    "VersionFormat": version_format,
                    "Releases": [
                        {
                            "Version": r["Version"],
                            "Url": self._release_uri(r),
                            "Checksum": r["Checksum"][-1],
                            "Description": r.get("Description", ""),
                        }
                        for r in candidates
                        if self._release_uri(r) and r.get("Checksum")
                    ],
                }
            )
        return updates_list

    def _release_eligible(
        self,
        rel_ver_str,
        cur_ver_str,
        allow_older,
        allow_reinstall,
        version_format=None,
    ):
        """Return True if a release is eligible to install over current, using
        fwupd's own version comparison.
        """
        if not rel_ver_str:
            return False
        try:
            rc = self._compare_versions(rel_ver_str, cur_ver_str or "0", version_format)
        except Exception:  # noqa: BLE001 - _compare_versions raises generic Exception
            return False
        if rc > 0:
            return True
        if rc == 0 and allow_reinstall:
            return True
        return bool(rc < 0 and allow_older)

    def _fwupd_get_releases(self, device_id, allow_older=False, allow_reinstall=False):
        """Run `fwupdmgr --json get-releases <id>` and return its Releases list.

        Returns ([], stderr_str) on failure so the caller can build a useful
        error message. stderr_str is "" when nothing went wrong.
        """
        cmd = [FWUPDMGR, "--json"]
        if allow_older:
            cmd.append("--allow-older")
        if allow_reinstall:
            cmd.append("--allow-reinstall")
        cmd += ["get-releases", "--", device_id]
        try:
            result = subprocess.run(cmd, capture_output=True, check=False)
        except OSError as e:
            return [], str(e)
        try:
            releases = json.loads(result.stdout.decode(errors="replace")).get(
                "Releases", []
            )
        except (json.JSONDecodeError, UnicodeDecodeError):
            releases = []
        stderr = result.stderr.decode(errors="replace").strip()
        return releases, stderr


def main():
    if os.geteuid() != 0:
        print("You need to have root privileges to run this script.\n")
        sys.exit(EXIT_CODES["ERROR"])

    q = QubesFwupdmgr()

    if len(sys.argv) < 2:
        q.help()
        sys.exit(1)

    metadata_url = None
    device_override = None
    firmware_sha = None
    whonix = False
    allow_older = False
    allow_reinstall = False
    force = False
    ignore_postquantum = False

    for arg in sys.argv:
        if "--url=" in arg:
            metadata_url = arg.replace("--url=", "")
            if not metadata_url.startswith(FWUPD_DOWNLOAD_PREFIX):
                print(
                    "Metadata must be stored in the Linux"
                    " Vendor Firmware Service (https://fwupd.org/)"
                )
                print("Exiting...")
                sys.exit(1)
        if "--sha=" in arg:
            firmware_sha = arg.replace("--sha=", "")
        if "--device=" in arg:
            device_override = arg.replace("--device=", "")
        if "--whonix" == arg:
            whonix = True
        if "--allow-older" == arg:
            allow_older = True
        if "--allow-reinstall" == arg:
            allow_reinstall = True
        if "--force" == arg:
            force = True
        if "--ignore-postquantum" == arg:
            ignore_postquantum = True

    q.validate_dom0_dirs()
    q.trusted_cleanup()
    q.refresh_metadata_after_bios_update()

    if not os.path.exists(FWUPD_DOM0_DIR):
        if metadata_url:
            q.refresh_metadata(
                whonix=whonix,
                metadata_url=metadata_url,
                ignore_postquantum=ignore_postquantum,
            )
        else:
            q.refresh_metadata_all(whonix=whonix)

    if sys.argv[1] == "get-updates":
        q.get_updates_qubes(allow_older=allow_older, allow_reinstall=allow_reinstall)
    elif sys.argv[1] == "get-devices":
        q.get_devices_qubes()
    elif sys.argv[1] == "get-remotes":
        q.get_remotes_qubes()
    elif sys.argv[1] == "update":
        q.update_firmware(
            whonix=whonix,
            allow_older=allow_older,
            allow_reinstall=allow_reinstall,
            force=force,
        )
    elif sys.argv[1] == "downgrade":
        q.downgrade_firmware(whonix=whonix)
    elif sys.argv[1] == "install":
        install_pos = [a for a in sys.argv[2:] if not a.startswith("--")]
        install_device_id = install_pos[0] if install_pos else None
        install_version = install_pos[1] if len(install_pos) > 1 else None
        if install_device_id and metadata_url:
            print("install: use either DEVICE-UUID or --url, not both")
            sys.exit(EXIT_CODES["ERROR"])
        if not install_device_id and not (metadata_url and firmware_sha):
            print(
                "install requires DEVICE-UUID [VERSION] or --url=<URL> --sha=<SHA256>"
            )
            sys.exit(EXIT_CODES["ERROR"])
        q.install_firmware(
            device_id=install_device_id,
            version=install_version,
            url=metadata_url,
            sha=firmware_sha,
            allow_older=allow_older,
            allow_reinstall=allow_reinstall,
            force=force,
            whonix=whonix,
        )
    elif sys.argv[1] == "clean":
        q.clean_cache()
    elif sys.argv[1] == "refresh":
        if metadata_url:
            q.refresh_metadata(
                whonix=whonix,
                metadata_url=metadata_url,
                ignore_postquantum=ignore_postquantum,
            )
        else:
            q.refresh_metadata_all(whonix=whonix, ignore_postquantum=ignore_postquantum)
    elif sys.argv[1] == "update-heads":
        q.heads_update(
            device=device_override,
            metadata_url=metadata_url,
            whonix=whonix,
            ignore_postquantum=ignore_postquantum,
        )
    else:
        q.help()
        sys.exit(1)


if __name__ == "__main__":
    main()
