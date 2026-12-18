---
title: Plugin: ACPI SBOM - Software Bill of Materials
---

## Introduction

The SBOM is an ACPI table where a platform can expose SBOM entries that document connected hardware.

These elements are typically system hardware components such as CSME and EC firmware.

At the moment the tables are just parsed, but in the future the daemon will make them available
for front-end software to parse and display.

## External Interface Access

This plugin requires read access to `/sys/firmware/acpi/tables`.

## Version Considerations

This plugin has been available since fwupd version `2027.0`.
