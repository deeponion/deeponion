#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Test DeepOnion 2 proof-of-stake consensus (doc/deeponion-consensus-spec.md, section 3).

- PoS blocks staked from P2WPKH and P2PKH outputs are accepted, relayed and
  synced, mixed with PoW blocks; P2PK outputs cannot stake.
- Stake modifier and kernel recorded in the block index.
- Coinstake rules: reward and fees, outputs anywhere, the kernel input reveals
  its script's key, inputs from the kernel's script, maturity of its outputs,
  never in the mempool.
- Block rules: signature, zero-value coinbase, coinstake position, kernel depth
  and spent kernels.
- Reorgs across PoW and PoS blocks, the maximum reorg depth, the end of the
  PoW phase and the future-time limit.
"""
import time
from decimal import Decimal

from test_framework.blocktools import (
    create_block,
    create_coinbase,
)
from test_framework.messages import (
    COIN,
    COutPoint,
    CTransaction,
    CTxIn,
    CTxInWitness,
    CTxOut,
)
from test_framework.pos import (
    REGTEST_POS_REWARD,
    Staker,
)
from test_framework.script import sign_input_segwitv0
from test_framework.script_util import key_to_p2pkh_script
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_not_equal,
    assert_raises_rpc_error,
)


class DeepOnionPoSTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True
        # Node 0 keeps coin statistics per block, which must follow coinstakes and reorgs.
        self.extra_args = [["-coinstatsindex"], [], []]

    def run_test(self):
        self.staker = Staker()
        self.other = Staker()
        node = self.nodes[0]
        self.generatetoaddress(node, 130, self.staker.address)
        # Mature coinbase coins of the staker, oldest first.
        self.coins = [self.staker.coinbase_coin(node, h) for h in range(1, 31)]
        # A coin of another key (mature by the time it is used).
        self.generatetoaddress(node, 1, self.other.address)
        self.foreign = self.other.coinbase_coin(node, node.getblockcount())

        self.test_stake_and_sync()
        self.test_script_types()
        self.test_mixed_chain()
        self.test_reward_and_fees()
        self.test_coinstake_rules()
        self.test_block_rules()
        self.test_kernel_rules()
        self.test_reorg()
        self.check_coin_stats()
        self.test_max_reorg_depth()
        self.test_pow_phase_end()
        self.test_future_limit()
        self.check_coin_stats()

    def stake(self, node=None, coins=None, **kwargs):
        """Stake a block on node from the next coin and return it."""
        node = node or self.nodes[0]
        block = self.staker.create_block(node, coins or [self.coins.pop(0)], **kwargs)
        assert_equal(node.submitblock(block.serialize().hex()), None)
        assert_equal(node.getbestblockhash(), block.hash_hex)
        return block

    def reject(self, block, reason, node=None):
        node = node or self.nodes[0]
        tip = node.getbestblockhash()
        assert_equal(node.submitblock(block.serialize().hex()), reason)
        assert_equal(node.getbestblockhash(), tip)

    def test_stake_and_sync(self):
        self.log.info("A staked block is accepted and synced, with its modifier and kernel recorded")
        prev = self.nodes[0].getblockheader(self.nodes[0].getbestblockhash())
        coin = self.coins[0]
        block = self.stake()
        self.sync_blocks()
        for node in self.nodes:
            header = node.getblockheader(block.hash_hex)
            assert header["proofofstake"]
            assert_equal(header["prevoutstake"], {"txid": f"{coin[0]:064x}", "vout": coin[1]})
            assert_not_equal(header["stakemodifier"], prev["stakemodifier"])
            assert_not_equal(int(header["stakemodifier"], 16), 0)
        assert not prev["proofofstake"]
        assert "prevoutstake" not in prev

        # The coinstake pays the stake plus the reward back; the coinbase pays nothing.
        coinstake_txid = block.vtx[1].txid_hex
        out = self.nodes[1].gettxout(coinstake_txid, 1)
        assert_equal(round(out["value"] * COIN), coin[2] + REGTEST_POS_REWARD)
        assert_equal(out["scriptPubKey"]["hex"], self.staker.script.hex())
        assert out["coinbase"]  # flagged like a coinbase: matures after 100 blocks
        assert all(o["value"] == 0 for o in self.nodes[1].getblock(block.hash_hex, 2)["tx"][0]["vout"])

    def test_script_types(self):
        self.log.info("P2PKH outputs can stake too; P2PK outputs, which show their key, cannot")
        node = self.nodes[0]
        stakers = [Staker("p2pkh"), Staker("p2pk")]
        heights = []
        for staker in stakers:
            self.generateblock(node, f"raw({staker.script.hex()})", [])
            heights.append(node.getblockcount())
        self.generatetoaddress(node, 100, self.other.address)
        p2pkh, p2pk = stakers
        # A P2PK kernel input reveals no key to sign the block with.
        self.reject(p2pk.create_block(node, [p2pk.coinbase_coin(node, heights[1])]), "bad-blk-signature")
        block = p2pkh.create_block(node, [p2pkh.coinbase_coin(node, heights[0])])
        assert_equal(node.submitblock(block.serialize().hex()), None)
        self.sync_blocks()

    def test_mixed_chain(self):
        self.log.info("PoW and PoS blocks interleave")
        kinds = []
        for pos in (True, False, True, True, False):
            if pos:
                self.stake()
            else:
                self.generatetoaddress(self.nodes[0], 1, self.other.address)
            kinds.append(pos)
        self.sync_blocks()
        tip = self.nodes[2].getblockcount()
        got = [self.nodes[2].getblockheader(self.nodes[2].getblockhash(h))["proofofstake"] for h in range(tip - 4, tip + 1)]
        assert_equal(got, kinds)

    def spend(self, coin, script, fee, staker=None):
        """A transaction spending a staker's P2WPKH coin to script, paying fee."""
        staker = staker or self.staker
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(coin[0], coin[1]))]
        tx.vout = [CTxOut(coin[2] - fee, script)]
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = [staker.pubkey]
        sign_input_segwitv0(tx, 0, key_to_p2pkh_script(staker.pubkey), coin[2], staker.key)
        return tx

    def test_reward_and_fees(self):
        self.log.info("The coinstake may claim the PoS reward plus the block's fees, not more")
        fee = 100000
        tx = self.spend(self.coins.pop(0), self.other.script, fee)
        kernel = self.coins.pop(0)
        self.reject(self.staker.create_block(self.nodes[0], [kernel], txs=[tx], reward=REGTEST_POS_REWARD + fee + 1), "bad-cs-amount")
        self.reject(self.staker.create_block(self.nodes[0], [kernel], reward=REGTEST_POS_REWARD + 1), "bad-cs-amount")
        block = self.stake(coins=[kernel], txs=[tx], reward=REGTEST_POS_REWARD + fee)
        self.sync_blocks()
        assert_equal(round(self.nodes[2].gettxout(block.vtx[1].txid_hex, 1)["value"] * COIN), kernel[2] + REGTEST_POS_REWARD + fee)

    def test_coinstake_rules(self):
        self.log.info("A coinstake may pay anywhere, such as a fresh address (cold staking aside)")
        node = self.nodes[0]
        kernel = self.coins.pop(0)
        coinstake = self.staker.create_coinstake([kernel], REGTEST_POS_REWARD)
        coinstake.vout[1].nValue -= COIN
        coinstake.vout.append(CTxOut(COIN, self.other.script))
        coinstake.wit.vtxinwit = []
        self.staker.sign_inputs(coinstake, [kernel[2]])
        self.stake(coins=[kernel], coinstake=coinstake)

        self.log.info("The kernel input reveals the key of the kernel's script, which signs the block")
        kernel = self.coins.pop(0)
        coinstake = self.staker.create_coinstake([kernel], REGTEST_POS_REWARD)
        coinstake.wit.vtxinwit = [CTxInWitness()]
        coinstake.wit.vtxinwit[0].scriptWitness.stack = [self.other.pubkey]
        sign_input_segwitv0(coinstake, 0, key_to_p2pkh_script(self.other.pubkey), kernel[2], self.other.key)
        # (The same block: a bad signature does not mark it invalid, so this order.)
        self.reject(self.staker.create_block(node, [kernel], coinstake=coinstake), "bad-blk-signature")
        self.reject(self.staker.create_block(node, [kernel], coinstake=coinstake, sign_key=self.other.key), "bad-cs-kernel-signer")

        self.log.info("A coinstake spends only outputs of the kernel's script")
        foreign = self.foreign
        coinstake = CTransaction()
        coinstake.vin = [CTxIn(COutPoint(kernel[0], kernel[1])), CTxIn(COutPoint(foreign[0], foreign[1]))]
        coinstake.vout = [CTxOut(0, b""), CTxOut(kernel[2] + foreign[2] + REGTEST_POS_REWARD, self.staker.script)]
        coinstake.wit.vtxinwit = [CTxInWitness(), CTxInWitness()]
        for i, (staker, value) in enumerate(((self.staker, kernel[2]), (self.other, foreign[2]))):
            coinstake.wit.vtxinwit[i].scriptWitness.stack = [staker.pubkey]
            sign_input_segwitv0(coinstake, i, key_to_p2pkh_script(staker.pubkey), value, staker.key)
        self.reject(self.staker.create_block(node, [kernel], coinstake=coinstake), "bad-cs-input-script")

        self.log.info("Several inputs of the kernel's script can be combined")
        extra = self.coins.pop(0)
        block = self.stake(coins=[kernel, extra])
        assert_equal(len(block.vtx[1].vin), 2)

        self.log.info("A coinstake is never accepted into the mempool")
        loose = self.staker.create_coinstake([self.coins[0]], 0)
        assert_raises_rpc_error(-26, "coinstake", node.sendrawtransaction, loose.serialize().hex())

        self.log.info("Coinstake outputs mature like coinbase outputs")
        out = (block.vtx[1].txid_int, 1, kernel[2] + extra[2] + REGTEST_POS_REWARD)
        assert_raises_rpc_error(-26, "bad-txns-premature-spend-of-coinbase", node.sendrawtransaction,
                                self.spend(out, self.other.script, 1000).serialize().hex())
        self.sync_blocks()

    def test_block_rules(self):
        self.log.info("PoS block rules: signature, zero-value coinbase, coinstake present and in place")
        node = self.nodes[0]
        kernel = self.coins[0]
        self.reject(self.staker.create_block(node, [kernel], sign_key=self.other.key), "bad-blk-signature")
        self.reject(self.staker.create_block(node, [kernel], coinbase_value=1), "bad-cb-pos-value")
        not_coinstake = self.spend(kernel, self.staker.script, 0)
        self.reject(self.staker.create_block(node, [kernel], coinstake=not_coinstake), "bad-cs-missing")

        # A coinstake in a PoW block.
        tip = node.getblockheader(node.getbestblockhash())
        pow_block = create_block(int(tip["hash"], 16), create_coinbase(tip["height"] + 1), ntime=tip["mediantime"] + 1,
                                 txlist=[self.staker.create_coinstake([kernel], 0)])
        pow_block.solve()
        self.reject(pow_block, "bad-cs-position")

    def test_kernel_rules(self):
        self.log.info("The kernel must be at least stake_min_depth (2 on regtest) deep and unspent")
        node = self.nodes[0]
        # A fresh (non-coinbase) output of the staker, confirmed in the next block.
        fresh_tx = self.spend(self.coins.pop(0), self.staker.script, 1000)
        self.stake(txs=[fresh_tx])
        fresh = (fresh_tx.txid_int, 0, fresh_tx.vout[0].nValue)
        self.reject(self.staker.create_block(node, [fresh]), "bad-cs-kernel-depth")
        self.generatetoaddress(node, 1, self.other.address)
        spent_kernel = fresh
        self.stake(coins=[fresh])  # depth 2: valid

        self.reject(self.staker.create_block(node, [spent_kernel]), "bad-cs-kernel-missing")
        self.sync_blocks()

    def test_reorg(self):
        self.log.info("Reorgs across PoW and PoS blocks")
        a, b = self.nodes[0], self.nodes[2]
        self.disconnect_nodes(1, 2)
        fork_coins = (self.coins.pop(0), self.coins.pop(0))
        orphaned = self.stake(node=a)
        self.stake(node=a)
        self.sync_blocks(self.nodes[0:2])
        # The other side stakes a longer chain, mixing PoW and PoS.
        self.stake(node=b, coins=[fork_coins[0]])
        self.generatetoaddress(b, 1, self.other.address, sync_fun=self.no_op)
        winner = self.stake(node=b, coins=[fork_coins[1]])
        self.connect_nodes(1, 2)
        self.sync_blocks()
        assert_equal(a.getbestblockhash(), winner.hash_hex)
        # The orphaned coinstake is not resurrected; its kernel is unspent again.
        assert orphaned.vtx[1].txid_hex not in a.getrawmempool()
        kernel = orphaned.vtx[1].vin[0].prevout
        assert a.gettxout(f"{kernel.hash:064x}", kernel.n) is not None
        self.coins.insert(0, (kernel.hash, kernel.n, round(a.gettxout(f"{kernel.hash:064x}", kernel.n)["value"] * COIN)))

    def check_coin_stats(self):
        self.log.info("The coin statistics index agrees with the UTXO set")
        node = self.nodes[0]
        self.wait_until(lambda: node.getindexinfo("coinstatsindex")["coinstatsindex"]["synced"])
        from_index = node.gettxoutsetinfo("muhash", use_index=True)
        from_utxos = node.gettxoutsetinfo("muhash", use_index=False)
        for key in ("muhash", "txouts", "total_amount", "height", "bestblock"):
            assert_equal(from_index[key], from_utxos[key])
        # Unspendable: the genesis subsidy (as upstream counts it) and a 1000 sat fee
        # left unclaimed in test_kernel_rules. Coinstake rewards are not.
        assert_equal(from_index["total_unspendable_amount"], Decimal("50.00001000"))

    def test_max_reorg_depth(self):
        self.log.info("-maxreorgdepth: a node refuses a fork deeper than the limit")
        self.restart_node(1, extra_args=["-maxreorgdepth=2"])
        self.connect_nodes(0, 1)
        self.connect_nodes(1, 2)
        self.sync_blocks()
        self.disconnect_nodes(0, 1)
        self.disconnect_nodes(1, 2)
        # Node 1 extends its chain by 3 blocks; node 2 builds 5 blocks from the old tip.
        self.generatetoaddress(self.nodes[1], 3, self.other.address, sync_fun=self.no_op)
        limited_tip = self.nodes[1].getbestblockhash()
        # (a different payee than node 1, so the blocks differ)
        self.generatetoaddress(self.nodes[2], 5, self.staker.address, sync_fun=self.no_op)
        with self.nodes[1].assert_debug_log(["bad-fork-too-deep"], timeout=10):
            self.connect_nodes(1, 2)
        assert_equal(self.nodes[1].getbestblockhash(), limited_tip)

        self.log.info("Without a limit the node follows the longer chain")
        self.restart_node(1)
        self.connect_nodes(0, 1)
        self.connect_nodes(1, 2)
        self.sync_blocks()
        assert_equal(self.nodes[1].getbestblockhash(), self.nodes[2].getbestblockhash())

    def test_pow_phase_end(self):
        self.log.info("After the PoW phase only PoS blocks are valid")
        node = self.nodes[0]
        height = node.getblockcount()
        self.restart_node(0, extra_args=[f"-powlastheight={height}"])
        assert_raises_rpc_error(-1, "bad-pow-height", self.generatetoaddress, node, 1, self.other.address, sync_fun=self.no_op)
        tip = node.getblockheader(node.getbestblockhash())
        pow_block = create_block(int(tip["hash"], 16), create_coinbase(height + 1, nValue=0), ntime=tip["mediantime"] + 1)
        pow_block.solve()
        self.reject(pow_block, "bad-pow-height")
        self.stake()
        self.restart_node(0)
        self.connect_nodes(0, 1)
        self.sync_blocks()

    def test_future_limit(self):
        self.log.info("-maxfutureblocktime: blocks too far ahead of the clock are rejected")
        node = self.nodes[0]
        self.restart_node(0, extra_args=["-maxfutureblocktime=120"])
        tip = node.getblockheader(node.getbestblockhash())
        for ahead, result in ((300, "time-too-new"), (60, None)):
            block = create_block(int(tip["hash"], 16), create_coinbase(tip["height"] + 1), ntime=int(time.time()) + ahead)
            block.solve()
            assert_equal(node.submitblock(block.serialize().hex()), result)
        self.restart_node(0)
        self.connect_nodes(0, 1)
        self.sync_blocks()


if __name__ == '__main__':
    DeepOnionPoSTest(__file__).main()
