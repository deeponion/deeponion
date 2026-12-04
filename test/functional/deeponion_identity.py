#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Test the DeepOnion 2 network identity on regtest.

- genesis block and coinbase
- user agent, config file name and ticker
- address and key encodings
- buried deployments active from the first block, no -testactivationheight
- no default signet
"""
import os

from test_framework.blocktools import TIME_GENESIS_BLOCK
from test_framework.messages import MAGIC_BYTES
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)

REGTEST_GENESIS = "2855b741116f73314e90c0c86b6e2310469d2c4b27ff33952eb23fb887a17112"
GENESIS_MERKLE = "b864260c6ea36b699e9e8bec0249f4fe836a0b8d264dc236728008c337115a70"


class DeepOnionIdentityTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.uses_wallet = None  # wallet checks run only when the wallet is compiled

    def run_test(self):
        node = self.nodes[0]
        self.test_genesis(node)
        self.test_names(node)
        self.test_magic(node)
        if self.is_wallet_compiled():
            self.test_addresses(node)
        self.test_deployments(node)
        self.test_signet_needs_challenge(node)

    def test_genesis(self, node):
        self.log.info("Check the regtest genesis block")
        assert_equal(node.getblockhash(0), REGTEST_GENESIS)
        genesis = node.getblock(REGTEST_GENESIS, 2)
        assert_equal(genesis["merkleroot"], GENESIS_MERKLE)
        assert_equal(genesis["time"], TIME_GENESIS_BLOCK)
        assert_equal(genesis["bits"], "207fffff")
        coinbase = genesis["tx"][0]
        assert_equal(len(coinbase["vout"]), 1)
        assert_equal(coinbase["vout"][0]["value"], 0)
        assert_equal(coinbase["vout"][0]["scriptPubKey"]["asm"], "OP_RETURN")
        timestamp = bytes.fromhex(coinbase["vin"][0]["coinbase"])[8:].decode()
        assert_equal(timestamp, "DeepOnion 2 - a new proof-of-stake chain on Bitcoin Core 32 - 04/Dec/2026")

    def test_names(self, node):
        self.log.info("Check user agent, config file name and ticker")
        assert node.getnetworkinfo()["subversion"].startswith("/DeepOnion:")
        assert os.path.isfile(os.path.join(node.datadir_path, "DOnion.conf"))
        assert "ONION2/kvB" in node.help("estimatesmartfee")

    def test_magic(self, node):
        self.log.info("Check the regtest message start over P2P")
        assert_equal(MAGIC_BYTES["regtest"], b"ONIR")
        # The framework's P2P connection frames every message with MAGIC_BYTES["regtest"].
        peer = node.add_p2p_connection(P2PInterface())
        peer.sync_with_ping()
        node.disconnect_p2ps()

    def test_addresses(self, node):
        self.log.info("Check address and key encodings")
        node.createwallet(wallet_name="identity")
        wallet = node.get_wallet_rpc("identity")
        assert wallet.getnewaddress(address_type="legacy").startswith("t")
        assert wallet.getnewaddress(address_type="p2sh-segwit").startswith("s")
        assert wallet.getnewaddress(address_type="bech32").startswith("onrt1q")
        assert wallet.getnewaddress(address_type="bech32m").startswith("onrt1p")
        # Bitcoin regtest addresses are not valid here.
        assert not node.validateaddress("bcrt1qar0srrr7xfkvy5l643lydnw9re59gtzzz4lxfa")["isvalid"]
        assert not node.validateaddress("mipcBbFg9gMiCh81Kj8tqqdgoZub1ZJRfn")["isvalid"]
        # A mainnet address is recognised as being for another network.
        assert_raises_rpc_error(-5, "Invalid or unsupported Base58-encoded address.", node.getaddressinfo, "1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2")

    def test_deployments(self, node):
        self.log.info("Check that every buried deployment is active from the first block")
        self.generate(node, 1)
        deployments = node.getdeploymentinfo()["deployments"]
        for name in ("bip34", "bip66", "bip65", "csv"):
            assert_equal(deployments[name], {"type": "buried", "active": True, "height": 1})
        assert_equal(deployments["segwit"], {"type": "buried", "active": True, "height": 0})

        self.log.info("Check that -testactivationheight is gone")
        self.stop_node(0)
        node.assert_start_raises_init_error(
            extra_args=["-testactivationheight=segwit@10"],
            expected_msg="Error: Error parsing command line arguments: Invalid parameter -testactivationheight=segwit@10",
        )

    def test_signet_needs_challenge(self, node):
        self.log.info("Check that there is no default signet")
        node.chain = "signet"
        node.replace_in_config([("regtest=", "signet="), ("[regtest]", "[signet]")])
        node.assert_start_raises_init_error(
            expected_msg="Error: There is no default signet network. Use -signetchallenge to specify the signet's block challenge.",
        )
        node.chain = "regtest"
        node.replace_in_config([("signet=", "regtest="), ("[signet]", "[regtest]")])
        self.start_node(0)
        assert_equal(node.getblockchaininfo()["chain"], "regtest")


if __name__ == '__main__':
    DeepOnionIdentityTest(__file__).main()
