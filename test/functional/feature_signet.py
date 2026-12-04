#!/usr/bin/env python3
# Copyright (c) 2019-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test basic signet functionality

DeepOnion: there is no default signet, so every signet here has an explicit
-signetchallenge. The "default" one uses Bitcoin's default signet challenge.
"""

from decimal import Decimal

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

# Bitcoin's default signet challenge (1-of-2 multisig).
SIGNET_DEFAULT_CHALLENGE = '512103ad5e0edad18cb1f0fc0d28a3d4f1f3e445640337489abb10404f2d1e086be430210359ef5021964fe22d6f8e05b2463c9540ce96883fe3b278760f048f5189f2e6c452ae'


class SignetParams:
    def __init__(self, challenge=None):
        # Prune to prevent disk space warning on CI systems with limited space,
        # when using networks other than regtest.
        # DeepOnion: a challenge is always required.
        self.challenge = SIGNET_DEFAULT_CHALLENGE if challenge is None else challenge
        self.shared_args = ["-prune=550", f"-signetchallenge={self.challenge}"]

class SignetBasicTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = "signet"
        self.num_nodes = 6
        self.setup_clean_chain = True
        self.signets = [
            SignetParams(challenge='51'), # OP_TRUE
            SignetParams(), # default challenge
            # default challenge as a 2-of-2, which means it should fail
            SignetParams(challenge='522103ad5e0edad18cb1f0fc0d28a3d4f1f3e445640337489abb10404f2d1e086be430210359ef5021964fe22d6f8e05b2463c9540ce96883fe3b278760f048f5189f2e6c452ae')
        ]

        self.extra_args = [
            self.signets[0].shared_args, self.signets[0].shared_args,
            self.signets[1].shared_args, self.signets[1].shared_args,
            self.signets[2].shared_args, self.signets[2].shared_args,
        ]

    def setup_network(self):
        self.setup_nodes()

        # Setup the three signets, which are incompatible with each other
        self.connect_nodes(0, 1)
        self.connect_nodes(2, 3)
        self.connect_nodes(4, 5)

    def run_test(self):
        self.log.info("basic tests using OP_TRUE challenge")

        self.log.info('getblockchaininfo')
        def check_getblockchaininfo(node_idx, signet_idx):
            blockchain_info = self.nodes[node_idx].getblockchaininfo()
            assert_equal(blockchain_info['chain'], 'signet')
            assert_equal(blockchain_info['signet_challenge'], self.signets[signet_idx].challenge)
        check_getblockchaininfo(node_idx=1, signet_idx=0)
        check_getblockchaininfo(node_idx=2, signet_idx=1)
        check_getblockchaininfo(node_idx=5, signet_idx=2)

        self.log.info('getmininginfo')
        def check_getmininginfo(node_idx, signet_idx):
            mining_info = self.nodes[node_idx].getmininginfo()
            assert_equal(mining_info['blocks'], 0)
            assert_equal(mining_info['chain'], 'signet')
            assert 'currentblocktx' not in mining_info
            assert 'currentblockweight' not in mining_info
            assert_equal(mining_info['networkhashps'], Decimal('0'))
            assert_equal(mining_info['pooledtx'], 0)
            assert_equal(mining_info['signet_challenge'], self.signets[signet_idx].challenge)
        check_getmininginfo(node_idx=0, signet_idx=0)
        check_getmininginfo(node_idx=3, signet_idx=1)
        check_getmininginfo(node_idx=4, signet_idx=2)

        # DeepOnion: the signet genesis difficulty needs ~5M hashes on average,
        # more than generate's default maxtries, so allow more and check it.
        self.generatetoaddress(self.nodes[0], 1, self.nodes[0].get_deterministic_priv_key().address, maxtries=10**9, sync_fun=self.no_op)
        assert_equal(self.nodes[0].getblockcount(), 1)

        # DeepOnion: upstream submits pregenerated blocks of Bitcoin's default
        # signet here; they don't connect to the DeepOnion signet genesis. All
        # custom signets share the genesis, so a block solved for the OP_TRUE
        # challenge must fail the other challenges.
        self.log.info("signet block with an incompatible solution")
        block = self.nodes[0].getblock(self.nodes[0].getbestblockhash(), 0)
        assert_equal(self.nodes[2].submitblock(block), 'bad-signet-blksig')
        assert_equal(self.nodes[4].submitblock(block), 'bad-signet-blksig')
        assert_equal(self.nodes[2].getblockcount(), 0)

        self.log.info("test that signet logs the network magic on node start")
        with self.nodes[0].assert_debug_log(["Signet derived magic (message start)"]):
            self.restart_node(0)
        self.stop_node(0)
        self.nodes[0].assert_start_raises_init_error(extra_args=["-signetchallenge=abc"], expected_msg="Error: -signetchallenge must be hex, not 'abc'.")
        self.nodes[0].assert_start_raises_init_error(extra_args=["-signetchallenge=abc"] * 2, expected_msg="Error: -signetchallenge cannot be multiple values.")
        self.log.info("test that there is no default signet")
        self.nodes[0].extra_args = ["-prune=550"]
        self.nodes[0].assert_start_raises_init_error(expected_msg="Error: There is no default signet network. Use -signetchallenge to specify the signet's block challenge.")


if __name__ == '__main__':
    SignetBasicTest(__file__).main()
