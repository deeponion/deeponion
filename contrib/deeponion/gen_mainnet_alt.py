#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Generate test/functional/data/mainnet_alt.json for mining_mainnet.py.

2016 DeepOnion mainnet PoW blocks, 12 s apart from the genesis block, so the
first retarget raises the difficulty by the maximum factor of 4. The blocks are
built exactly as mining_mainnet.py builds them; only their nonces are ground,
by grind_nonce (build it from grind_nonce.c in this directory).

Usage: gen_mainnet_alt.py <grind_nonce binary> [threads]
Takes about 2 hours on 6 cores.
"""
import json
import os
import subprocess
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
sys.path.insert(0, os.path.join(ROOT, "test", "functional"))

from mining_mainnet import build_block  # noqa: E402
from test_framework.messages import uint256_from_compact  # noqa: E402

GENESIS_HASH = "00000193f770e97bcdcbf7f8344a5d62ed5ced23ae5b8266365b6ce4befa7907"
GENESIS_TIME = 1796342400
SPACING = 12  # seconds; under a quarter of the 60 s target, so the retarget is clamped at 4x


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    grinder = sys.argv[1]
    threads = sys.argv[2] if len(sys.argv) > 2 else "4"
    prev_hash = GENESIS_HASH
    timestamps, nonces = [], []
    for height in range(1, 2017):
        timestamp = GENESIS_TIME + height * SPACING
        block = build_block(height, prev_hash, timestamp, 0)
        prefix = block.serialize()[:76].hex()
        target = f"{uint256_from_compact(block.nBits):064x}"
        nonce = int(subprocess.run([grinder, prefix, target, threads], check=True, capture_output=True, text=True).stdout)
        block.nNonce = nonce
        assert block.hash_int <= uint256_from_compact(block.nBits)
        timestamps.append(timestamp)
        nonces.append(nonce)
        prev_hash = block.hash_hex
        if height % 100 == 0:
            print(f"height {height}", file=sys.stderr)
    with open(os.path.join(ROOT, "test", "functional", "data", "mainnet_alt.json"), "w") as f:
        json.dump({"timestamps": timestamps, "nonces": nonces}, f, indent=4)
        f.write("\n")


if __name__ == "__main__":
    main()
