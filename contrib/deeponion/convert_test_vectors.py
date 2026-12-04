#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Re-encode Bitcoin addresses and WIF keys in test files for DeepOnion.

Upstream test vectors embed Bitcoin mainnet/testnet/regtest addresses and
private keys. This rewrites every string that decodes as a *valid* Bitcoin
encoding to the same payload under DeepOnion's prefixes (see
doc/deeponion-porting-plan.md, section 2):

    base58 P2PKH   0 -> 90 ('d')    111 -> 127 ('t')
    base58 P2SH    5 -> 63 ('S')    196 -> 125 ('s')
    WIF          128 -> 218         239 -> 255
    bech32 HRP    bc -> on           tb -> to        bcrt -> onrt

Strings whose checksum doesn't verify (deliberately invalid vectors) are left
unchanged. Extended keys (xpub/tpub/...) are unchanged because DeepOnion keeps
Bitcoin's BIP32 version bytes.

Usage: contrib/deeponion/convert_test_vectors.py FILE...
"""
import hashlib
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "test", "functional"))
from test_framework.segwit_addr import bech32_decode, bech32_encode  # noqa: E402

B58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"
B58_VERSIONS = {0: 90, 5: 63, 128: 218, 111: 127, 196: 125, 239: 255}
HRPS = {"bc": "on", "tb": "to", "bcrt": "onrt"}


def sha256d(b):
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()


def b58decode_check(s):
    n = 0
    for c in s:
        n = n * 58 + B58.index(c)
    raw = n.to_bytes((n.bit_length() + 7) // 8, "big")
    raw = b"\x00" * (len(s) - len(s.lstrip("1"))) + raw
    if len(raw) < 5 or sha256d(raw[:-4])[:4] != raw[-4:]:
        return None
    return raw[:-4]


def b58encode_check(b):
    b = b + sha256d(b)[:4]
    n = int.from_bytes(b, "big")
    out = ""
    while n:
        n, r = divmod(n, 58)
        out = B58[r] + out
    return "1" * (len(b) - len(b.lstrip(b"\x00"))) + out


def convert_b58(s):
    payload = b58decode_check(s)
    if payload is None or payload[0] not in B58_VERSIONS:
        return s
    body = payload[1:]
    is_addr = len(body) == 20 and payload[0] in (0, 5, 111, 196)
    is_wif = payload[0] in (128, 239) and (len(body) == 32 or (len(body) == 33 and body[-1] == 1))
    if not (is_addr or is_wif):
        return s
    return b58encode_check(bytes([B58_VERSIONS[payload[0]]]) + body)


def convert_bech32(s):
    encoding, hrp, data = bech32_decode(s)
    if hrp is None or hrp not in HRPS:
        return s
    out = bech32_encode(encoding, HRPS[hrp], data)
    return out.upper() if s.isupper() else out


B58_RE = re.compile(r"(?<![0-9A-Za-z])[1-9A-HJ-NP-Za-km-z]{25,52}(?![0-9A-Za-z])")
BECH32_RE = re.compile(r"(?<![0-9A-Za-z])(?:bcrt|bc|tb|BCRT|BC|TB)1[02-9ac-hj-np-zAC-HJ-NP-Z]{6,90}(?![0-9A-Za-z])")


def convert_text(text):
    text = BECH32_RE.sub(lambda m: convert_bech32(m.group(0)), text)
    text = B58_RE.sub(lambda m: convert_b58(m.group(0)), text)
    return text


def main():
    for path in sys.argv[1:]:
        with open(path, encoding="utf8") as f:
            old = f.read()
        new = convert_text(old)
        if new != old:
            with open(path, "w", encoding="utf8") as f:
                f.write(new)
            print(f"converted {path}")


if __name__ == "__main__":
    main()
