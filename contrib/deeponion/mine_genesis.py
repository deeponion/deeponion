#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Mine a DeepOnion 2 genesis block.

Builds the same genesis block as CreateGenesisBlock() in
src/kernel/chainparams.cpp and searches for a nonce whose SHA256d header hash
meets the target encoded in nBits. Prints the values to paste into the chain
params (nTime, nNonce, nBits, genesis hash, merkle root).

Example:
    contrib/deeponion/mine_genesis.py --time 1796342400 --bits 0x1e01ffff

Keep GENESIS_TIMESTAMP and GENESIS_OUTPUT_SCRIPT in sync with
src/kernel/chainparams.cpp.
"""
import argparse
import hashlib
import multiprocessing
import struct
import sys

# Must match src/kernel/chainparams.cpp (DeepOnion genesis block).
GENESIS_TIMESTAMP = b"DeepOnion 2 - a new proof-of-stake chain on Bitcoin Core 32 - 04/Dec/2026"
GENESIS_OUTPUT_SCRIPT = bytes([0x6a])  # OP_RETURN: the genesis output is unspendable anyway
GENESIS_REWARD = 0


def sha256d(b: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(b).digest()).digest()


def push_data(data: bytes) -> bytes:
    if len(data) < 0x4c:
        return bytes([len(data)]) + data
    if len(data) <= 0xff:
        return bytes([0x4c, len(data)]) + data
    return bytes([0x4d]) + struct.pack("<H", len(data)) + data


def compact_size(n: int) -> bytes:
    if n < 0xfd:
        return bytes([n])
    if n <= 0xffff:
        return b"\xfd" + struct.pack("<H", n)
    return b"\xfe" + struct.pack("<I", n)


def coinbase_tx() -> bytes:
    # scriptSig = CScript() << 486604799 << CScriptNum(4) << timestamp
    script_sig = push_data(struct.pack("<I", 486604799)) + push_data(b"\x04") + push_data(GENESIS_TIMESTAMP)
    tx = struct.pack("<i", 1)                                   # version
    tx += compact_size(1)                                       # vin count
    tx += b"\x00" * 32 + struct.pack("<I", 0xffffffff)          # null prevout
    tx += compact_size(len(script_sig)) + script_sig
    tx += struct.pack("<I", 0xffffffff)                         # sequence
    tx += compact_size(1)                                       # vout count
    tx += struct.pack("<q", GENESIS_REWARD)
    tx += compact_size(len(GENESIS_OUTPUT_SCRIPT)) + GENESIS_OUTPUT_SCRIPT
    tx += struct.pack("<I", 0)                                  # locktime
    return tx


def target_from_bits(bits: int) -> int:
    exponent = bits >> 24
    mantissa = bits & 0x007fffff
    return mantissa << (8 * (exponent - 3)) if exponent > 3 else mantissa >> (8 * (3 - exponent))


def search(args):
    header_prefix, target, start, step = args
    nonce = start
    while nonce <= 0xffffffff:
        h = sha256d(header_prefix + struct.pack("<I", nonce))
        if int.from_bytes(h, "little") <= target:
            return nonce
        nonce += step
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--time", type=int, required=True, help="genesis nTime (unix seconds)")
    parser.add_argument("--bits", type=lambda x: int(x, 0), required=True, help="genesis nBits, e.g. 0x1e01ffff")
    parser.add_argument("--version", type=int, default=1, help="block nVersion (default: 1)")
    parser.add_argument("--jobs", type=int, default=multiprocessing.cpu_count())
    args = parser.parse_args()

    merkle_root = sha256d(coinbase_tx())  # single transaction: merkle root == txid
    header_prefix = (struct.pack("<i", args.version) + b"\x00" * 32 + merkle_root
                     + struct.pack("<II", args.time, args.bits))
    target = target_from_bits(args.bits)

    with multiprocessing.Pool(args.jobs) as pool:
        for nonce in pool.imap_unordered(search, [(header_prefix, target, i, args.jobs) for i in range(args.jobs)]):
            if nonce is not None:
                pool.terminate()
                break
        else:
            sys.exit("no nonce found; change --time")

    block_hash = sha256d(header_prefix + struct.pack("<I", nonce))
    print(f"nTime       {args.time}")
    print(f"nNonce      {nonce}")
    print(f"nBits       {args.bits:#010x}")
    print(f"nVersion    {args.version}")
    print(f"hash        {block_hash[::-1].hex()}")
    print(f"merkle root {merkle_root[::-1].hex()}")


if __name__ == "__main__":
    main()
