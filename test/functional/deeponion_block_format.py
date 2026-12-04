#!/usr/bin/env python3
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
"""Test the DeepOnion 2 block format (doc/deeponion-consensus-spec.md, section 2).

- PoW blocks keep Bitcoin's serialization.
- PoS blocks (nVersion bit 30) carry a block signature after the transactions,
  in blocks and compact blocks but not in headers messages.
- Until the PoS rules exist (Phase 3), PoS blocks and headers are rejected with
  bad-pos-not-enabled, over RPC and P2P.
"""
from test_framework.blocktools import (
    create_block,
    create_coinbase,
)
from test_framework.messages import (
    BLOCK_VERSION_POS_BIT,
    CBlock,
    CBlockHeader,
    HeaderAndShortIDs,
    from_hex,
    msg_block,
    msg_cmpctblock,
    msg_headers,
    msg_sendcmpct,
    ser_vector,
)
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)

SIG = bytes(range(70))


class DeepOnionBlockFormatTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def next_block(self, pos=False):
        node = self.nodes[0]
        tip = node.getbestblockhash()
        height = node.getblockcount() + 1
        block = create_block(int(tip, 16), create_coinbase(height), ntime=node.getblockheader(tip)["mediantime"] + 1)
        if pos:
            block.nVersion |= BLOCK_VERSION_POS_BIT
            block.vchBlockSig = SIG
        block.solve()
        return block

    def run_test(self):
        node = self.nodes[0]
        self.generate(node, 1)

        self.log.info("PoW blocks keep Bitcoin's serialization")
        block = self.next_block()
        raw = block.serialize()
        block.vchBlockSig = SIG  # ignored: PoW blocks have no signature field
        assert_equal(block.serialize(), raw)
        assert_equal(len(raw), 80 + 1 + len(block.vtx[0].serialize()))
        assert_equal(node.submitblock(raw.hex()), None)
        assert_equal(node.getblock(block.hash_hex, 0), raw.hex())
        assert_equal(from_hex(CBlock(), node.getblock(block.hash_hex, 0)).vchBlockSig, b"")

        self.log.info("PoS blocks carry a signature after the transactions")
        pos_block = self.next_block(pos=True)
        pos_raw = pos_block.serialize()
        without_sig = CBlock(pos_block)
        without_sig.vtx = pos_block.vtx
        without_sig.vchBlockSig = b""
        # header || vtx || compact size || signature
        assert_equal(pos_raw, without_sig.serialize()[:-1] + bytes([len(SIG)]) + SIG)
        assert_equal(from_hex(CBlock(), pos_raw.hex()).vchBlockSig, SIG)

        self.log.info("submitblock decodes PoS blocks and rejects them until Phase 3")
        assert_equal(node.submitblock(pos_raw.hex()), "bad-pos-not-enabled")
        # A PoS block without the signature field doesn't decode.
        truncated = pos_raw[:-(len(SIG) + 1)]
        assert_raises_rpc_error(-22, "Block decode failed", node.submitblock, truncated.hex())
        assert_raises_rpc_error(-25, "bad-pos-not-enabled", node.submitheader, CBlockHeader(pos_block).serialize().hex())
        assert_equal(node.getbestblockhash(), block.hash_hex)

        self.log.info("headers messages carry no signature: an 80-byte header plus a zero count")
        headers = msg_headers([CBlock(pos_block)])
        assert_equal(ser_vector(headers.headers), b"\x01" + CBlockHeader(pos_block).serialize() + b"\x00")

        self.log.info("A peer sending a PoS block is rejected")
        peer = node.add_p2p_connection(P2PInterface())
        with node.assert_debug_log(expected_msgs=["bad-pos-not-enabled"]):
            peer.send_without_ping(msg_block(pos_block))
            peer.wait_for_disconnect()
        assert_equal(node.getbestblockhash(), block.hash_hex)

        self.log.info("A peer sending a PoS header is disconnected")
        peer = node.add_p2p_connection(P2PInterface())
        with node.assert_debug_log(expected_msgs=["header with invalid proof of work"]):
            peer.send_without_ping(msg_headers([CBlockHeader(pos_block)]))
            peer.wait_for_disconnect()

        self.log.info("A peer sending a PoS compact block is disconnected after the signature is read")
        peer = node.add_p2p_connection(P2PInterface())
        peer.send_and_ping(msg_sendcmpct(announce=False, version=2))
        cmpct = HeaderAndShortIDs()
        cmpct.initialize_from_block(pos_block, use_witness=True)
        p2p_cmpct = cmpct.to_p2p()
        assert_equal(p2p_cmpct.vchBlockSig, SIG)
        assert p2p_cmpct.serialize().endswith(bytes([len(SIG)]) + SIG)
        with node.assert_debug_log(expected_msgs=["bad-pos-not-enabled"]):
            peer.send_without_ping(msg_cmpctblock(p2p_cmpct))
            peer.wait_for_disconnect()
        assert_equal(node.getbestblockhash(), block.hash_hex)

        self.log.info("PoW blocks are still accepted over P2P")
        peer = node.add_p2p_connection(P2PInterface())
        good = self.next_block()
        peer.send_and_ping(msg_block(good))
        assert_equal(node.getbestblockhash(), good.hash_hex)


if __name__ == '__main__':
    DeepOnionBlockFormatTest(__file__).main()
