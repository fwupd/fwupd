#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""
Generates a test certificate using the composite ML-DSA-87 algorithm OID.

Needs OpenSSL >= 3.5 (for ML-DSA-87). The certificate is only an ML-DSA-87 certificate
with the algorithm OIDs rewritten to MLDSA87-ECDSA-P384-SHA512 (1.3.6.1.5.5.7.6.49), so it
is structurally representative -- including being ~7.5KB -- but NOT cryptographically valid;
never use it for trust.

Usage: generate-pqc-test-certificate.py OUTFILE.pem
"""

import base64
import subprocess
import sys
import tempfile
from pathlib import Path

OID_MLDSA87 = bytes.fromhex("608648016503040313")
OID_COMPOSITE = bytes.fromhex("2b06010505070631")  # 1.3.6.1.5.5.7.6.49


def read_tlv(b, i):
    tag, length, j = b[i], b[i + 1], i + 2
    if length & 0x80:
        n = length & 0x7F
        length = int.from_bytes(b[j : j + n], "big")
        j += n
    return tag, j, length


def enc_len(n):
    if n < 0x80:
        return bytes([n])
    r = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(r)]) + r


def to_composite(b):
    out, i = b"", 0
    while i < len(b):
        tag, j, length = read_tlv(b, i)
        body = b[j : j + length]
        if tag == 0x06 and body == OID_MLDSA87:
            body = OID_COMPOSITE
        elif tag & 0x20:
            body = to_composite(body)
        out += bytes([tag]) + enc_len(len(body)) + body
        i = j + length
    return out


def main(outfile):
    with tempfile.TemporaryDirectory() as d:
        key = Path(d) / "m.key"
        der = Path(d) / "m.der"
        subprocess.run(
            ["openssl", "genpkey", "-algorithm", "ML-DSA-87", "-out", str(key)],
            check=True,
        )
        subprocess.run(
            [
                "openssl", "req", "-x509", "-new", "-key", str(key),
                "-subj", "/C=US/O=fwupd/CN=Composite PQC Test CA",
                "-days", "36500", "-outform", "DER", "-out", str(der),
            ],
            check=True,
        )  # fmt: skip
        b64 = base64.b64encode(to_composite(der.read_bytes())).decode()
    lines = [b64[i : i + 64] for i in range(0, len(b64), 64)]
    Path(outfile).write_text(
        "\n".join(
            ["-----BEGIN CERTIFICATE-----", *lines, "-----END CERTIFICATE-----", ""]
        )
    )


if __name__ == "__main__":
    main(sys.argv[1])
