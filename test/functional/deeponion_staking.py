#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Test wallet staking and cold staking (doc/deeponion-porting-plan.md, Phase 4).

- generatestake stakes a block from the wallet's coins; the coinstake claims
  the reward plus the block's fees and pays a fresh address of the wallet, and
  the wallet treats it like a coinbase.
- The staking thread stakes while switched on (setstaking).
- A coinstake whose block is reorganized away is abandoned, so its kernel can
  stake again.
- -reservebalance keeps coins out of staking.
- Cold staking: an owner delegates an address to a staker key
  (delegatestakeaddress); the staker imports it (importstakedelegation) and
  stakes its coins, which it can neither spend nor count as its own, while the
  owner keeps spending them. The address has no key path: the owner spends
  through a leaf of their own.
"""
from decimal import Decimal
import time

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)

REWARD = Decimal("1")  # regtest PoS base reward
COINBASE = Decimal("50")
# BIP341's unspendable internal key.
NUMS_H = "50929b74c1a04954b78b4b6035e97a5e078a5a0f28ec96d547bfee9ace803ac0"


class DeepOnionStakingTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def run_test(self):
        self.owner = self.nodes[0]
        self.other = self.nodes[1]
        self.generatetoaddress(self.owner, 130, self.owner.getnewaddress())

        self.test_generatestake()
        self.test_staking_thread()
        self.test_orphaned_coinstake()
        self.test_reserve_balance()
        self.test_cold_staking()

    def coinstake(self, node, blockhash):
        block = node.getblock(blockhash, 2)
        assert block["proofofstake"]
        return block["tx"][1]

    def test_generatestake(self):
        self.log.info("getstakinginfo reports the wallet's weight; staking is off by default on regtest")
        info = self.owner.getstakinginfo()
        assert_equal(info["enabled"], False)
        assert_equal(info["staking"], False)
        assert_equal(info["status"], "staking is off")
        assert_equal(info["weight"], self.owner.getbalances()["mine"]["trusted"])
        assert_equal(info["weight"], 30 * COINBASE)
        assert_equal(info["delegated"], 0)

        self.log.info("generatestake stakes a block whose coinstake claims the reward and the fees")
        txid = self.owner.sendtoaddress(self.other.getnewaddress(), 1)
        fee = -self.owner.gettransaction(txid)["fee"]
        blockhash = self.owner.generatestake()[0]
        assert txid in [tx["txid"] for tx in self.owner.getblock(blockhash, 2)["tx"]]
        coinstake = self.coinstake(self.owner, blockhash)
        assert_equal(coinstake["vout"][0]["value"], 0)
        staked = sum(self.owner.gettransaction(vin["txid"])["details"][0]["amount"] for vin in coinstake["vin"])
        assert_equal(sum(out["value"] for out in coinstake["vout"]), staked + REWARD + fee)
        kernel = coinstake["vin"][0]
        kernel_address = self.owner.gettransaction(kernel["txid"], True, True)["decoded"]["vout"][kernel["vout"]]["scriptPubKey"]["address"]
        for out in coinstake["vout"][1:]:
            address = out["scriptPubKey"]["address"]
            assert address != kernel_address
            assert_equal(out["scriptPubKey"]["type"], "witness_v0_keyhash")
            assert self.owner.getaddressinfo(address)["ismine"]

        self.log.info("The wallet treats the coinstake as generated and immature")
        wtx = self.owner.gettransaction(coinstake["txid"])
        assert_equal(wtx["generated"], True)
        assert_equal(wtx["confirmations"], 1)
        assert all(u["txid"] != coinstake["txid"] for u in self.owner.listunspent())
        assert self.owner.getbalances()["mine"]["immature"] >= staked + REWARD + fee
        self.sync_all()
        assert_equal(self.other.getbestblockhash(), blockhash)

    def test_staking_thread(self):
        self.log.info("The staking thread stakes while switched on")
        height = self.owner.getblockcount()
        assert_equal(self.owner.setstaking(True), True)
        assert_equal(self.owner.getstakinginfo()["staking"], True)
        self.wait_until(lambda: self.owner.getblockcount() >= height + 3)
        assert_equal(self.owner.setstaking(False), False)
        info = self.owner.getstakinginfo()
        assert_equal((info["enabled"], info["staking"], info["status"]), (False, False, "staking is off"))
        for h in range(height + 1, height + 4):
            self.coinstake(self.owner, self.owner.getblockhash(h))
        # Stopped: once an attempt under way has finished, no more blocks.
        time.sleep(1)
        height = self.owner.getblockcount()
        time.sleep(2)
        assert_equal(self.owner.getblockcount(), height)
        self.sync_all()

    def test_orphaned_coinstake(self):
        self.log.info("A coinstake whose block is reorganized away is abandoned and its kernel stakes again")
        self.disconnect_nodes(0, 1)
        blockhash = self.owner.generatestake(1)[0]
        coinstake = self.coinstake(self.owner, blockhash)
        kernel = coinstake["vin"][0]
        assert all((u["txid"], u["vout"]) != (kernel["txid"], kernel["vout"]) for u in self.owner.listunspent())
        self.generatetoaddress(self.other, 2, self.other.getnewaddress(), sync_fun=self.no_op)
        self.connect_nodes(0, 1)
        self.sync_blocks()
        assert_equal(self.owner.getblock(blockhash)["confirmations"], -1)
        assert_equal(self.owner.gettransaction(coinstake["txid"])["confirmations"], 0)
        assert any((u["txid"], u["vout"]) == (kernel["txid"], kernel["vout"]) for u in self.owner.listunspent())
        self.owner.generatestake(1)
        self.sync_all()

    def test_reserve_balance(self):
        self.log.info("-reservebalance keeps coins out of staking")
        weight = self.owner.getstakinginfo()["weight"]
        self.restart_node(0, extra_args=[f"-reservebalance={weight}"])
        self.connect_nodes(0, 1)
        assert_equal(self.owner.getstakinginfo()["weight"], 0)
        assert_raises_rpc_error(-1, "no coins to stake", self.owner.generatestake)
        # The largest coins are kept back first, until the reserve is covered.
        self.restart_node(0, extra_args=[f"-reservebalance={weight - COINBASE}"])
        self.connect_nodes(0, 1)
        assert 0 < self.owner.getstakinginfo()["weight"] <= COINBASE
        self.restart_node(0)
        self.connect_nodes(0, 1)
        assert_equal(self.owner.getstakinginfo()["weight"], weight)

    def test_cold_staking(self):
        self.log.info("An owner delegates an address to a staker key")
        self.other.createwallet("staker")
        staker = self.other.get_wallet_rpc("staker")
        staker_key = staker.getaddressinfo(staker.getnewaddress())["pubkey"]
        delegation = self.owner.delegatestakeaddress(staker_key, "cold")
        cold = delegation["address"]
        assert delegation["descriptor"].startswith(f"tr({NUMS_H},{{pk(")
        assert f"stake({staker_key[2:]})" in delegation["descriptor"]
        assert_equal(self.owner.getaddressinfo(cold)["ismine"], True)
        assert_equal(self.owner.getaddressinfo(cold)["labels"], ["cold"])
        big = self.owner.sendtoaddress(cold, 100)
        small = self.owner.sendtoaddress(cold, 30)
        self.generatetoaddress(self.owner, 2, self.owner.getnewaddress())
        cold_coins = {u["txid"]: u["vout"] for u in self.owner.listunspent() if u["address"] == cold}
        assert_equal(set(cold_coins), {big, small})

        self.log.info("The staker imports it: it stakes the coins but they are not its own")
        assert_equal(staker.importstakedelegation(delegation["descriptor"])["address"], cold)
        info = staker.getstakinginfo()
        assert_equal(info["weight"], 130)
        assert_equal(info["delegated"], 130)
        assert_equal(staker.getbalances()["mine"]["trusted"], 0)
        assert_equal(staker.listunspent(), [])
        assert_raises_rpc_error(-6, "Insufficient funds", staker.sendtoaddress, self.owner.getnewaddress(), 1)
        raw = staker.createrawtransaction([{"txid": big, "vout": cold_coins[big]}], {self.owner.getnewaddress(): 99})
        assert_equal(staker.signrawtransactionwithwallet(raw)["complete"], False)

        self.log.info("The staker stakes a delegated coin; the stake and reward stay at the owner's address")
        blockhash = staker.generatestake(1)[0]
        coinstake = self.coinstake(self.other, blockhash)
        kernel = coinstake["vin"][0]
        assert_equal(len(coinstake["vin"]), 1)
        assert_equal(len(kernel["txinwitness"]), 3)  # signature, cold-staking leaf, control block
        staked = 100 if kernel["txid"] == big else 30
        assert_equal([out["scriptPubKey"].get("address") for out in coinstake["vout"][1:]], [cold])
        assert_equal(coinstake["vout"][1]["value"], staked + REWARD)
        self.sync_all()
        assert_equal(self.owner.gettransaction(coinstake["txid"])["generated"], True)
        assert_equal(staker.getstakinginfo()["delegated"], 130 - staked)
        assert_equal(staker.getbalances()["mine"]["trusted"], 0)

        self.log.info("The owner still spends the other delegated coin")
        other_coin = small if kernel["txid"] == big else big
        result = self.owner.send(outputs=[{self.owner.getnewaddress(): 10}],
                                 inputs=[{"txid": other_coin, "vout": cold_coins[other_coin]}], add_inputs=False)
        assert result["complete"]
        spend = self.owner.gettransaction(result["txid"], True, True)["decoded"]
        assert_equal(len(spend["vin"][0]["txinwitness"]), 3)  # signature, pk(OWNER) leaf, control block
        assert_equal(spend["vin"][0]["txinwitness"][1], "20" + spend["vin"][0]["txinwitness"][1][2:66] + "ac")
        self.generatetoaddress(self.owner, 1, self.owner.getnewaddress())
        assert_equal(staker.getstakinginfo()["delegated"], 0)
        assert_equal(staker.getbalances()["mine"]["trusted"], 0)


if __name__ == '__main__':
    DeepOnionStakingTest(__file__).main()
