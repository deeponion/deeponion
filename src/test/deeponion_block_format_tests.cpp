// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

// DeepOnion: block format and PoS index data (doc/deeponion-consensus-spec.md, section 2).

#include <blockencodings.h>
#include <chain.h>
#include <chainparams.h>
#include <consensus/validation.h>
#include <pos/header.h>
#include <primitives/block.h>
#include <serialize.h>
#include <streams.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <validation.h>
#include <versionbits.h>
#include <versionbits_impl.h>

#include <boost/test/unit_test.hpp>

#include <vector>

namespace {
const std::vector<unsigned char> SIG{0x30, 0x01, 0x02, 0x03};

CBlock RegtestGenesis()
{
    return CreateChainParams(ArgsManager{}, ChainType::REGTEST)->GenesisBlock();
}

CBlock MakePoS(CBlock block)
{
    block.nVersion |= BLOCK_VERSION_POS_BIT;
    block.vchBlockSig = SIG;
    return block;
}

template <typename T>
std::vector<unsigned char> Ser(const T& obj)
{
    DataStream ss{};
    ss << TX_WITH_WITNESS(obj);
    return {UCharCast(ss.data()), UCharCast(ss.data() + ss.size())};
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(deeponion_block_format_tests, RegTestingSetup)

BOOST_AUTO_TEST_CASE(pos_bit)
{
    BOOST_CHECK_EQUAL(BLOCK_VERSION_POS_BIT, 0x40000000);
    // Outside the BIP9 deployment bits and the version-bits top bits.
    BOOST_CHECK_EQUAL(BLOCK_VERSION_POS_BIT & ((1 << VERSIONBITS_NUM_BITS) - 1), 0);
    BOOST_CHECK_EQUAL(BLOCK_VERSION_POS_BIT & VERSIONBITS_TOP_BITS, 0);

    CBlockHeader header{RegtestGenesis()};
    BOOST_CHECK(!header.IsProofOfStake());
    header.nVersion |= BLOCK_VERSION_POS_BIT;
    BOOST_CHECK(header.IsProofOfStake());
    BOOST_CHECK_GT(header.nVersion, 0);
}

BOOST_AUTO_TEST_CASE(pow_block_serialization_unchanged)
{
    // A PoW block serializes exactly as in Bitcoin: no signature field, even if set.
    CBlock block{RegtestGenesis()};
    const auto bitcoin_bytes{Ser(block)};
    BOOST_CHECK_EQUAL(bitcoin_bytes.size(), 80 + 1 + Ser(*block.vtx[0]).size());
    block.vchBlockSig = SIG;
    BOOST_CHECK(Ser(block) == bitcoin_bytes);

    CBlock read;
    SpanReader{bitcoin_bytes} >> TX_WITH_WITNESS(read);
    BOOST_CHECK_EQUAL(read.GetHash(), block.GetHash());
    BOOST_CHECK(read.vchBlockSig.empty());
}

BOOST_AUTO_TEST_CASE(pos_block_signature_serialized)
{
    const CBlock pow{RegtestGenesis()};
    const CBlock pos{MakePoS(pow)};
    CBlock pos_nosig{pos};
    pos_nosig.vchBlockSig.clear();

    // The signature follows the transactions as a byte vector.
    const auto bytes{Ser(pos)};
    std::vector<unsigned char> expected{Ser(pos_nosig)};
    BOOST_CHECK_EQUAL(expected.back(), 0x00); // empty vector
    expected.back() = SIG.size();
    expected.insert(expected.end(), SIG.begin(), SIG.end());
    BOOST_CHECK(bytes == expected);

    CBlock read;
    SpanReader{bytes} >> TX_WITH_WITNESS(read);
    BOOST_CHECK(read.IsProofOfStake());
    BOOST_CHECK(read.vchBlockSig == SIG);
    BOOST_CHECK_EQUAL(read.GetHash(), pos.GetHash());

    // Not part of the block ID or the merkle root; part of the size and weight.
    BOOST_CHECK_EQUAL(pos.GetHash(), pos_nosig.GetHash());
    BOOST_CHECK_EQUAL(GetBlockWeight(pos), GetBlockWeight(pos_nosig) + WITNESS_SCALE_FACTOR * SIG.size());

    // A PoS block whose signature field is missing doesn't deserialize.
    auto cut{Ser(pos_nosig)};
    cut.pop_back();
    CBlock truncated;
    BOOST_CHECK_THROW(SpanReader{cut} >> TX_WITH_WITNESS(truncated), std::ios_base::failure);
}

BOOST_AUTO_TEST_CASE(pos_header_without_transactions)
{
    // The headers message sends blocks without transactions: no signature, so
    // PoS headers are 80 bytes plus a zero transaction count, as in Bitcoin.
    CBlock header_only{CBlockHeader{MakePoS(RegtestGenesis())}};
    header_only.vchBlockSig = SIG;
    const auto bytes{Ser(header_only)};
    BOOST_CHECK_EQUAL(bytes.size(), 81U);
    BOOST_CHECK_EQUAL(bytes.back(), 0x00);

    CBlock read;
    SpanReader{bytes} >> TX_WITH_WITNESS(read);
    BOOST_CHECK(read.IsProofOfStake());
    BOOST_CHECK(read.vtx.empty());
    BOOST_CHECK(read.vchBlockSig.empty());
}

BOOST_AUTO_TEST_CASE(compact_block_signature)
{
    const CBlock pos{MakePoS(RegtestGenesis())};
    const CBlockHeaderAndShortTxIDs cmpct{pos, /*nonce=*/42};
    BOOST_CHECK(cmpct.vchBlockSig == SIG);

    DataStream stream{};
    stream << cmpct;
    CBlockHeaderAndShortTxIDs read;
    stream >> read;
    BOOST_CHECK(stream.empty());
    BOOST_CHECK(read.vchBlockSig == SIG);

    PartiallyDownloadedBlock partial{m_node.mempool.get()};
    BOOST_REQUIRE_EQUAL(partial.InitData(read, {}), READ_STATUS_OK);
    CBlock filled;
    BOOST_REQUIRE_EQUAL(partial.FillBlock(filled, {}, /*segwit_active=*/true), READ_STATUS_OK);
    BOOST_CHECK_EQUAL(filled.GetHash(), pos.GetHash());
    BOOST_CHECK(filled.vchBlockSig == SIG);
    BOOST_CHECK(Ser(filled) == Ser(pos));

    // PoW compact blocks are unchanged: no signature field.
    const CBlockHeaderAndShortTxIDs pow_cmpct{RegtestGenesis(), /*nonce=*/42};
    DataStream pow_stream{}, pos_stream{};
    pow_stream << pow_cmpct;
    pos_stream << cmpct;
    BOOST_CHECK_EQUAL(pos_stream.size(), pow_stream.size() + 1 + SIG.size());
}

BOOST_AUTO_TEST_CASE(disk_block_index)
{
    LOCK(cs_main);
    const COutPoint kernel{Txid::FromUint256(uint256::ONE), 7};
    const uint256 modifier{uint256{"0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20"}};

    for (const bool is_pos : {false, true}) {
        BOOST_TEST_CONTEXT("pos=" << is_pos)
        {
            CBlock block{RegtestGenesis()};
            if (is_pos) block = MakePoS(block);
            CBlockIndex index{block};
            index.nHeight = 5;
            index.nStakeModifier = modifier;
            if (is_pos) index.prevoutStake = kernel;
            BOOST_CHECK_EQUAL(index.IsProofOfStake(), is_pos);

            DataStream ss{};
            ss << CDiskBlockIndex{&index};
            CDiskBlockIndex read;
            ss >> read;
            BOOST_CHECK(ss.empty());
            BOOST_CHECK_EQUAL(read.nHeight, 5);
            BOOST_CHECK_EQUAL(read.nStakeModifier, modifier);
            BOOST_CHECK_EQUAL(read.ConstructBlockHash(), block.GetHash());
            if (is_pos) {
                BOOST_CHECK(read.prevoutStake == kernel);
            } else {
                BOOST_CHECK(read.prevoutStake.IsNull());
            }
        }
    }

    // Only PoS entries store the kernel prevout (36 bytes).
    CBlockIndex pow_index{RegtestGenesis()}, pos_index{MakePoS(RegtestGenesis())};
    pow_index.prevoutStake = kernel; // ignored for PoW blocks
    DataStream pow_ss{}, pos_ss{};
    pow_ss << CDiskBlockIndex{&pow_index};
    pos_ss << CDiskBlockIndex{&pos_index};
    BOOST_CHECK_EQUAL(pos_ss.size(), pow_ss.size() + 36);
}

BOOST_AUTO_TEST_CASE(header_proof)
{
    const auto& consensus{Params().GetConsensus()};
    const CBlock genesis{RegtestGenesis()};
    BOOST_CHECK_EQUAL(pos::GetPoWHash(genesis), genesis.GetHash());
    BOOST_CHECK(pos::CheckHeaderProof(genesis, consensus));

    // Mainnet genesis with a wrong nonce fails proof of work.
    CBlockHeader bad{CreateChainParams(ArgsManager{}, ChainType::MAIN)->GenesisBlock()};
    const auto& main_consensus{CreateChainParams(ArgsManager{}, ChainType::MAIN)->GetConsensus()};
    BOOST_CHECK(pos::CheckHeaderProof(bad, main_consensus));
    bad.nNonce ^= 1;
    BlockValidationState state;
    BOOST_CHECK(!pos::CheckHeaderProof(bad, main_consensus, state));
    BOOST_CHECK_EQUAL(state.GetRejectReason(), "high-hash");

    // A PoS header carries no proof of work: its kernel is checked with the
    // block (src/pos/stake.cpp), so any hash passes here.
    CBlockHeader pos_header{bad};
    pos_header.nVersion |= BLOCK_VERSION_POS_BIT;
    BlockValidationState pos_state;
    BOOST_CHECK(pos::CheckHeaderProof(pos_header, main_consensus, pos_state));
    BOOST_CHECK(pos_state.IsValid());
}

BOOST_AUTO_TEST_CASE(version_bits_ignore_pos_bit)
{
    BOOST_CHECK_EQUAL(pos::VersionBitsVersion(VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT | 0x4), VERSIONBITS_TOP_BITS | 0x4);

    Consensus::BIP9Deployment dep;
    dep.bit = 2;
    const VersionBitsConditionChecker checker{dep};
    BOOST_CHECK(checker.Condition(VERSIONBITS_TOP_BITS | 0x4));
    BOOST_CHECK(checker.Condition(VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT | 0x4));
    BOOST_CHECK(!checker.Condition(VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT));

    // The block template never sets the PoS bit.
    LOCK(cs_main);
    const auto version{m_node.chainman->m_versionbitscache.ComputeBlockVersion(m_node.chainman->ActiveChain().Tip(), Params().GetConsensus())};
    BOOST_CHECK_EQUAL(version & BLOCK_VERSION_POS_BIT, 0);
}

BOOST_AUTO_TEST_CASE(validation_accepts_pos_header)
{
    const CBlockIndex* tip{WITH_LOCK(cs_main, return m_node.chainman->ActiveChain().Tip())};
    CBlockHeader header;
    header.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT;
    header.hashPrevBlock = tip->GetBlockHash();
    header.nTime = tip->nTime + 1;
    header.nBits = UintToArith256(Params().GetConsensus().pos.pos_limit).GetCompact();

    // A PoS header with the PoS target is stored, though its block is not yet known.
    BlockValidationState state;
    BOOST_CHECK(m_node.chainman->ProcessNewBlockHeaders(std::vector{header}, /*min_pow_checked=*/true, state));
    BOOST_CHECK(state.IsValid());
    BOOST_CHECK(WITH_LOCK(cs_main, return m_node.chainman->m_blockman.LookupBlockIndex(header.GetHash())) != nullptr);

    // One with another target is not.
    header.nBits = 0x1d00ffff;
    BlockValidationState bad_state;
    BOOST_CHECK(!m_node.chainman->ProcessNewBlockHeaders(std::vector{header}, /*min_pow_checked=*/true, bad_state));
    BOOST_CHECK_EQUAL(bad_state.GetRejectReason(), "bad-diffbits");
    BOOST_CHECK(WITH_LOCK(cs_main, return m_node.chainman->m_blockman.LookupBlockIndex(header.GetHash())) == nullptr);
}

BOOST_AUTO_TEST_SUITE_END()
