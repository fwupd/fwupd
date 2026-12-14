#!/usr/bin/python3
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Converts the Dediprog ChipInfoDb.dedicfg (UTF-16 XML) into CFI quirks for the dediprog plugin.
#
# Only chips that the generic programming sequence in the plugin handles are emitted. Anything
# else (AAI programming, multi-die, octal, SST26, AT45, NAND, ...) is skipped on purpose so that
# the plugin refuses to read or write them, as no FirmwareSizeMax will be set.

import argparse
import re
import sys
from collections import defaultdict

# classes using the default read and page program sequence of the vendor tool
CLASSES_3BYTE = {
    "UniversalSPINor",
    "MX25Lxxx",
    "EN25Xxx",
    "P25Qxx",
    "S25FLxxx",
    "MX25VxxxF",
    "MX25Rxxx",
    "Micron_UniversalSPINor",
}

# classes using 4-byte fast read (0x0C) and 4-byte page program (0x12)
CLASSES_4BYTE = {
    "UniversalSPINor_Large",
    "Micron_UniversalSPINor_Large",
}

# the SF600 cannot supply these
UNSUPPORTED_VOLTAGES = {"1.2V"}

# the only opcodes that mean "erase the whole chip"
CHIP_ERASE_OPCODES = {0xC7, 0x60}

# the vendor database is wrong about these, so use the capacity in the datasheet
SIZE_OVERRIDES = {
    "014014": 0x100000,  # S25FL208K is 8Mbit
    "A16017": 0x800000,  # FM25LQ64I3 is 64Mbit
    "A16019": 0x2000000,  # FM25LQ256I3 is 256Mbit
}

# the vendor database size disagrees with both the JEDEC capacity code and the part name, and it
# has not been checked against a datasheet; refusing the chip is safer than guessing
EXCLUDED_FLASH_IDS = {
    "017919",  # S79FL256S (one die)
    "1C7319",  # EN25QY256A
    "2CCB18",  # N25W128A11
    "856316",  # PY25R32LB
    "C22719",  # MX66L25685G (for one die)
}

# the vendor database has the wrong chip erase opcode, this one is Write Status Register
ERASE_OVERRIDES = {
    "C44012": 0xC7,  # GT25Q20C
}


def _parse(path):
    with open(path, encoding="utf-16") as f:
        data = f.read()
    for tag in re.findall(r"<Chip [^>]*/>", data):
        yield dict(re.findall(r'(\w+)="([^"]*)"', tag))


def _int(value, default=0):
    try:
        return int(value, 0)
    except (TypeError, ValueError):
        return default


def _is_generic(chip):
    if chip.get("ICType") != "SPI_NOR":
        return False
    if chip.get("Voltage") in UNSUPPORTED_VOLTAGES:
        return False
    if _int(chip.get("IDNumber")) != 3 or _int(chip.get("RDIDCommand")) & 0xFF != 0x9F:
        return False
    if _int(chip.get("PageSizeInByte")) != 256:
        return False
    cls = chip.get("Class")
    addr_width = _int(chip.get("AddrWidth"))
    if cls in CLASSES_3BYTE:
        return addr_width == 3 and _int(chip.get("ChipSizeInKByte")) <= 0x4000
    if cls in CLASSES_4BYTE:
        return (
            addr_width == 4
            and _int(chip.get("ReadCmd")) & 0xFF == 0x0C
            and _int(chip.get("ProgramCmd")) & 0xFF == 0x12
        )
    return False


def _flash_id(chip):
    value = chip.get("JedecDeviceID", "")
    if re.fullmatch(r"0x[0-9A-Fa-f]{6}", value):
        return value[2:].upper()
    return None


def _parse_quirk(path):
    """Returns the keys of each flash ID section, e.g. {"EF40": {"Name": "W25Qxxx"}}"""
    sections = defaultdict(dict)
    current = None
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()

            # any other kind of section must not have its keys applied to the previous chip
            if line.startswith("["):
                match = re.fullmatch(r"\[CFI\\FLASHID_(\w+)\]", line)
                current = match.group(1) if match else None
            elif current and "=" in line and not line.startswith("#"):
                key, value = line.split("=", 1)
                sections[current][key.strip()] = value.strip()
    return sections


def _inherited(sections, flash_id):
    """Returns the keys already applied to this flash ID, by manufacturer, device and chip"""
    values = {}
    for length in (2, 4, 6):
        values.update(sections.get(flash_id[:length], {}))
    return values


def _same(a, b):
    try:
        return int(a, 0) == int(b, 0)
    except ValueError:
        return a == b


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("chipdb", help="path to ChipInfoDb.dedicfg")
    parser.add_argument(
        "--existing",
        action="append",
        default=[],
        help="quirk file with flash IDs to merge with, rather than repeat",
    )
    args = parser.parse_args()

    existing = defaultdict(dict)
    for path in args.existing:
        for flash_id, values in _parse_quirk(path).items():
            existing[flash_id].update(values)

    # all the rows are needed, as an unnamed row can still share an ID with a named one
    groups = defaultdict(list)
    for chip in _parse(args.chipdb):
        flash_id = _flash_id(chip)
        if flash_id is None:
            continue
        groups[flash_id].append(chip)

    def skip(flash_id, reason):
        print(f"skipping {flash_id}: {reason}", file=sys.stderr)

    print(
        "# Generated by contrib/dediprog-chipdb-to-quirk.py from the Dediprog ChipInfoDb.dedicfg"
    )
    print("# Do not edit by hand.")
    emitted = 0
    for flash_id in sorted(groups):
        chips = groups[flash_id]
        if flash_id in EXCLUDED_FLASH_IDS:
            continue

        # an ID shared with a chip we cannot program the same way is ambiguous
        if not all(_is_generic(c) for c in chips):
            continue

        # the geometry has to agree for the chips sharing an ID
        sizes = {_int(c.get("ChipSizeInKByte")) * 1024 for c in chips}
        if flash_id in SIZE_OVERRIDES:
            sizes = {SIZE_OVERRIDES[flash_id]}
        if len(sizes) != 1 or 0 in sizes:
            continue
        size = next(iter(sizes))

        # the plugin addresses the chip using four bytes when it is larger than 16MiB, so
        # the size has to agree with what the vendor row says about the address width
        four_byte = {c.get("Class") in CLASSES_4BYTE for c in chips}
        if len(four_byte) != 1 or next(iter(four_byte)) != (size > 0x1000000):
            skip(flash_id, "size does not agree with the address width")
            continue

        pages = {_int(c.get("PageSizeInByte")) for c in chips}
        sectors = {_int(c.get("SectorSizeInByte")) for c in chips}
        blocks = {
            _int(c.get("BlockSizeInByte") or c.get("BlcokSizeInByte")) for c in chips
        }
        erases = {_int(c.get("EraseCmd")) & 0xFF for c in chips}
        if flash_id in ERASE_OVERRIDES:
            erases = {ERASE_OVERRIDES[flash_id]}

        # without a chip erase opcode the plugin could not erase before programming
        if not erases <= CHIP_ERASE_OPCODES:
            continue

        # chips sharing an ID may spell the same erase differently, in which case use the default
        if len(erases) > 1:
            erases = {0xC7}

        # the longest of the chips sharing the ID, in seconds, or zero if unspecified
        erase_time = max(_int(c.get("ChipEraseTime")) for c in chips)

        # what the chip needs, less what the existing entries already say about it
        wanted = {
            "FirmwareSizeMax": hex(size),
            "CfiDeviceCmdChipErase": hex(next(iter(erases))),
        }
        for key, values in (
            ("CfiDevicePageSize", pages),
            ("CfiDeviceSectorSize", sectors),
            ("CfiDeviceBlockSize", blocks),
        ):
            if len(values) == 1 and 0 not in values:
                wanted[key] = hex(next(iter(values)))
        inherited = _inherited(existing, flash_id)

        # the existing entries are curated by hand, so are not overridden by the vendor data
        conflict = [
            k
            for k in ("FirmwareSizeMax", "CfiDeviceCmdChipErase")
            if k in inherited and not _same(inherited[k], wanted[k])
        ]
        if conflict:
            skip(flash_id, f"{', '.join(conflict)} differs from the existing entry")
            continue

        lines = [f"[CFI\\FLASHID_{flash_id}]"]
        if flash_id not in existing:
            names = sorted({c["TypeName"].strip() for c in chips if c.get("TypeName")})
            if names:
                lines.append(f"Name = {'/'.join(names[:4])}")
        for key, value in wanted.items():
            if key not in inherited:
                lines.append(f"{key} = {value}")
        if erase_time > 0:
            lines.append(f"DediprogChipEraseTime = {erase_time}")
        lines.append("Flags = dediprog-supported")
        print()
        print("\n".join(lines))
        emitted += 1
    print(f"emitted {emitted} of {len(groups)} flash IDs", file=sys.stderr)


if __name__ == "__main__":
    main()
