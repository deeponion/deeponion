#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""DeepOnion: build proof-of-stake blocks in tests.

See doc/deeponion-consensus-spec.md, sections 2 and 3. A staker is a key whose
P2WPKH (or P2PKH) outputs are staked; Staker.create_block() builds and signs a
PoS block on top of a given block. (P2PK outputs cannot stake: the type is
kept to test that.)
"""
from .address import key_to_p2wpkh
from .blocktools import (
    add_witness_commitment,
    create_block,
    create_coinbase,
)
from .key import ECKey
from .messages import (
    BLOCK_VERSION_POS_BIT,
    COIN,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
    hash256,
    ser_uint256,
)
from .script import (
    CScript,
    sign_input_legacy,
    sign_input_segwitv0,
)
from .script_util import (
    key_to_p2pk_script,
    key_to_p2pkh_script,
    key_to_p2wpkh_script,
)

# Regtest keeps the PoS target at its limit (pos_no_retargeting).
REGTEST_POS_BITS = 0x207fffff
# Regtest PoS base reward (consensus.pos.pos_base_reward).
REGTEST_POS_REWARD = 1 * COIN
VERSIONBITS_TOP_BITS = 0x20000000


def target_from_compact(nbits):
    size = nbits >> 24
    word = nbits & 0x007fffff
    return word >> (8 * (3 - size)) if size <= 3 else word << (8 * (size - 3))


def stake_modifier(node, blockhash):
    return int(node.getblockheader(blockhash)["stakemodifier"], 16)


def kernel_hash(modifier, txid, vout, time):
    """Kernel hash as an integer: H(modifier || prevout.hash || prevout.n || time)."""
    data = ser_uint256(modifier) + ser_uint256(txid) + vout.to_bytes(4, "little") + time.to_bytes(4, "little")
    return int.from_bytes(hash256(data), "little")


def check_kernel(kernel, amount, nbits):
    return kernel // amount <= target_from_compact(nbits)


class Staker:
    """A key that stakes its outputs (script_type: p2wpkh or p2pkh; p2pk cannot)."""

    def __init__(self, script_type="p2wpkh"):
        self.key = ECKey()
        self.key.generate()
        self.pubkey = self.key.get_pubkey().get_bytes()
        self.script_type = script_type
        if script_type == "p2wpkh":
            self.script = key_to_p2wpkh_script(self.pubkey)
        elif script_type == "p2pkh":
            self.script = key_to_p2pkh_script(self.pubkey)
        else:
            self.script = key_to_p2pk_script(self.pubkey)

    @property
    def address(self):
        assert self.script_type == "p2wpkh"
        return key_to_p2wpkh(self.pubkey)

    def coinbase_coin(self, node, height):
        """(txid, vout, value) of the coinbase output of the block at height, paid to this staker."""
        block = node.getblock(node.getblockhash(height), 2)
        tx = block["tx"][0]
        for out in tx["vout"]:
            if bytes.fromhex(out["scriptPubKey"]["hex"]) == bytes(self.script):
                return (int(tx["txid"], 16), out["n"], round(out["value"] * COIN))
        raise AssertionError(f"block {height} does not pay the staker")

    def sign_inputs(self, tx, values):
        for i, value in enumerate(values):
            if self.script_type == "p2wpkh":
                tx.wit.vtxinwit.append(CTxInWitness())
                tx.wit.vtxinwit[i].scriptWitness.stack = [self.pubkey]
                sign_input_segwitv0(tx, i, key_to_p2pkh_script(self.pubkey), value, self.key)
            elif self.script_type == "p2pkh":
                tx.vin[i].scriptSig = CScript([self.pubkey])
                sign_input_legacy(tx, i, self.script, self.key)
            else:
                sign_input_legacy(tx, i, self.script, self.key)

    def create_coinstake(self, coins, reward, *, pay_to=None):
        """Coinstake spending coins [(txid, vout, value)], paying their total plus reward back."""
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(txid, vout)) for txid, vout, _ in coins]
        total = sum(value for _, _, value in coins) + reward
        tx.vout = [CTxOut(0, b""), CTxOut(total, pay_to if pay_to is not None else self.script)]
        self.sign_inputs(tx, [value for _, _, value in coins])
        return tx

    def create_block(self, node, coins, *, prev_hash=None, time=None, reward=REGTEST_POS_REWARD, txs=(),
                     coinstake=None, coinbase_value=0, sign_key=None, nbits=REGTEST_POS_BITS):
        """A signed PoS block on prev_hash (default: the node's tip) staking coins[0] as kernel."""
        prev_hash = prev_hash or node.getbestblockhash()
        prev = node.getblockheader(prev_hash)
        height = prev["height"] + 1
        if coinstake is None:
            coinstake = self.create_coinstake(coins, reward)
        coinbase = create_coinbase(height, nValue=coinbase_value)
        block = create_block(int(prev_hash, 16), coinbase, ntime=time or prev["mediantime"] + 1,
                             version=VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT,
                             txlist=[coinstake] + list(txs))
        block.nBits = nbits
        # Find a timestamp whose kernel meets the target (immediate on regtest).
        if time is None:
            modifier = int(prev["stakemodifier"], 16)
            txid, vout, value = coins[0]
            while not check_kernel(kernel_hash(modifier, txid, vout, block.nTime), value, nbits):
                block.nTime += 1
        add_witness_commitment(block)
        self.sign_block(block, sign_key)
        return block

    def sign_block(self, block, key=None):
        block.hashMerkleRoot = block.calc_merkle_root()
        block.vchBlockSig = (key or self.key).sign_compact(block.hash_int.to_bytes(32, "little"))
