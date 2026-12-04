#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Test the Fake Stake defences (doc/deeponion-consensus-spec.md, section 3.9).

PoS headers and blocks cost nothing to make, so a node must not store or keep
what it cannot check:
- A PoS block off the tip is stored with its stake modifier, and its kernel is
  checked before it is stored whenever the answer is certain.
- An unrequested PoS block whose kernel cannot be checked yet, or that reuses a
  stake seen in another block, is not stored (and not marked invalid: the node
  can still fetch it on purpose).
- A peer may send only a limited number of new PoS headers that fork off the
  active chain below its tip; the budget refills with time.
"""
import time

from test_framework.blocktools import create_block, create_coinbase
from test_framework.messages import (
    BLOCK_VERSION_POS_BIT,
    CBlockHeader,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
    msg_block,
    msg_headers,
)
from test_framework.p2p import P2PInterface
from test_framework.pos import (
    REGTEST_POS_BITS,
    VERSIONBITS_TOP_BITS,
    Staker,
)
from test_framework.script import sign_input_segwitv0
from test_framework.script_util import key_to_p2pkh_script
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)

BUDGET = 1000  # MAX_SIDE_POS_HEADERS in net_processing.cpp


class DeepOnionFakeStakeTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def run_test(self):
        self.node = self.nodes[0]
        self.staker = Staker()
        self.generatetoaddress(self.node, 130, self.staker.address)
        self.coins = [self.staker.coinbase_coin(self.node, h) for h in range(1, 31)]

        self.test_side_block_modifier()
        self.test_side_kernel_checked_before_storing()
        self.test_unknown_kernel()
        self.test_duplicate_stake()
        self.test_header_budget()

    def stake(self, coin, **kwargs):
        block = self.staker.create_block(self.node, [coin], **kwargs)
        assert_equal(self.node.submitblock(block.serialize().hex()), None)
        return block

    def has_data(self, blockhash):
        try:
            self.node.getblock(blockhash)
            return True
        except Exception:
            return False

    def tip_status(self, blockhash):
        return next(t["status"] for t in self.node.getchaintips() if t["hash"] == blockhash)

    def test_side_block_modifier(self):
        self.log.info("A PoS block stored off the tip gets its stake modifier")
        parent = self.node.getbestblockhash()
        tip = self.stake(self.coins.pop(0))
        side = self.staker.create_block(self.node, [self.coins.pop(0)], prev_hash=parent)
        assert_equal(self.node.submitblock(side.serialize().hex()), "inconclusive")
        assert_equal(self.node.getbestblockhash(), tip.hash_hex)
        header = self.node.getblockheader(side.hash_hex)
        assert_equal(header["confirmations"], -1)
        assert int(header["stakemodifier"], 16) != 0
        assert_equal(header["prevoutstake"]["txid"], f"{side.vtx[1].vin[0].prevout.hash:064x}")

    def test_side_kernel_checked_before_storing(self):
        self.log.info("A side block whose kernel is certainly invalid is rejected before it is stored")
        # A coin confirmed at the fork point: one block deep for a side block on it.
        tx = CTransaction()
        spent = self.coins.pop(0)
        tx.vin = [CTxIn(COutPoint(spent[0], spent[1]))]
        tx.vout = [CTxOut(spent[2] - 1000, self.staker.script)]
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = [self.staker.pubkey]
        sign_input_segwitv0(tx, 0, key_to_p2pkh_script(self.staker.pubkey), spent[2], self.staker.key)
        fork = self.stake(self.coins.pop(0), txs=[tx])
        self.stake(self.coins.pop(0))
        shallow = (tx.txid_int, 0, tx.vout[0].nValue)
        side = self.staker.create_block(self.node, [shallow], prev_hash=fork.hash_hex)
        peer = self.node.add_p2p_connection(P2PInterface())
        with self.node.assert_debug_log(["bad-cs-kernel-depth"]):
            peer.send_without_ping(msg_block(side))
            peer.wait_for_disconnect()
        assert_equal(self.tip_status(side.hash_hex), "invalid")
        assert not self.has_data(side.hash_hex)

    def test_unknown_kernel(self):
        self.log.info("An unrequested side block whose kernel cannot be checked yet is not stored")
        parent = self.node.getblockheader(self.node.getbestblockhash())["previousblockhash"]
        fake_coin = (0x1234, 0, 50 * 10**8)  # no such output
        side = self.staker.create_block(self.node, [fake_coin], prev_hash=parent)
        peer = self.node.add_p2p_connection(P2PInterface())
        with self.node.assert_debug_log(["whose kernel cannot be checked yet"]):
            peer.send_and_ping(msg_block(side))
        assert peer.is_connected
        assert not self.has_data(side.hash_hex)
        assert_equal(self.tip_status(side.hash_hex), "headers-only")

        self.log.info("Requested, it is stored, and its kernel is checked when the node tries to connect it")
        assert_equal(self.node.submitblock(side.serialize().hex()), "inconclusive")
        assert self.has_data(side.hash_hex)
        tip = self.node.getbestblockhash()
        child = self.staker.create_block(self.node, [self.coins.pop(0)], prev_hash=side.hash_hex)
        self.node.submitblock(child.serialize().hex())
        assert_equal(self.node.getbestblockhash(), tip)
        assert_equal(self.tip_status(child.hash_hex), "invalid")
        peer.peer_disconnect()

    def test_duplicate_stake(self):
        self.log.info("An unrequested block reusing a stake already seen is not stored, but can be fetched")
        parent = self.node.getbestblockhash()
        grandparent = self.node.getblockheader(parent)["previousblockhash"]
        coin = self.coins.pop(0)
        stake_time = self.node.getblockheader(parent)["mediantime"] + 100
        # The stake is first seen in a side block...
        side = self.staker.create_block(self.node, [coin], prev_hash=grandparent, time=stake_time)
        assert_equal(self.node.submitblock(side.serialize().hex()), "inconclusive")
        # ...then the staker uses it again, with the same time, on the tip.
        dup = self.staker.create_block(self.node, [coin], time=stake_time)
        assert_equal(dup.nTime, side.nTime)
        peer = self.node.add_p2p_connection(P2PInterface())
        with self.node.assert_debug_log(["its stake was used by block " + side.hash_hex]):
            peer.send_and_ping(msg_block(dup))
        assert not self.has_data(dup.hash_hex)
        # Announced, as peers relay blocks, it has more work than the tip: the node asks for it.
        peer.send_without_ping(msg_headers([CBlockHeader(dup)]))
        peer.wait_for_getdata([dup.hash_int])
        peer.send_and_ping(msg_block(dup))
        assert_equal(self.node.getbestblockhash(), dup.hash_hex)
        peer.peer_disconnect()

    def side_pos_headers(self, prev_hash, count, start_time):
        headers = []
        for i in range(count):
            header = CBlockHeader()
            header.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT
            header.hashPrevBlock = int(prev_hash, 16)
            header.hashMerkleRoot = i + 1
            header.nTime = start_time + i
            header.nBits = REGTEST_POS_BITS
            prev_hash = header.hash_hex
            headers.append(header)
        return headers

    def test_header_budget(self):
        self.log.info("A peer may send a limited number of new PoS headers off the active chain")
        tip = self.node.getblockheader(self.node.getbestblockhash())
        fork = tip["previousblockhash"]
        now = int(time.time())
        self.node.setmocktime(now)
        start = self.node.getblockheader(fork)["mediantime"] + 1
        headers = self.side_pos_headers(fork, BUDGET + 10, start)

        peer = self.node.add_p2p_connection(P2PInterface())
        peer.send_and_ping(msg_headers(headers[:BUDGET]))
        assert_equal(self.node.getblockheader(headers[BUDGET - 1].hash_hex)["height"], tip["height"] - 1 + BUDGET)
        # The budget is spent; it refills by one per PoS target spacing (60 s).
        self.node.setmocktime(now + 5 * 60)
        peer.send_and_ping(msg_headers(headers[BUDGET:BUDGET + 5]))
        with self.node.assert_debug_log(["too many proof-of-stake headers off the active chain"]):
            peer.send_without_ping(msg_headers(headers[BUDGET + 5:BUDGET + 6]))
            peer.wait_for_disconnect()
        assert_raises_rpc_error(-5, "Block not found", self.node.getblockheader, headers[BUDGET + 5].hash_hex)

        self.log.info("Another peer has its own budget, and headers extending the tip are not counted")
        peer = self.node.add_p2p_connection(P2PInterface())
        peer.send_and_ping(msg_headers(self.side_pos_headers(fork, BUDGET, start + 5000)))
        ahead = self.side_pos_headers(self.node.getbestblockhash(), 3, tip["mediantime"] + 1000)
        peer.send_and_ping(msg_headers(ahead))
        assert peer.is_connected
        peer.peer_disconnect()
        self.node.setmocktime(0)

        self.log.info("A PoW block still extends the chain")
        tip = self.node.getblockheader(self.node.getbestblockhash())
        block = create_block(int(tip["hash"], 16), create_coinbase(tip["height"] + 1), ntime=tip["mediantime"] + 1)
        block.solve()
        assert_equal(self.node.submitblock(block.serialize().hex()), None)


if __name__ == '__main__':
    DeepOnionFakeStakeTest(__file__).main()
