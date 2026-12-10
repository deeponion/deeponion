// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

// DeepOnion: proof-of-stake consensus rules (doc/deeponion-consensus-spec.md, section 3).
// End-to-end staking, relay and reorgs are covered by test/functional/deeponion_pos.py.

#include <arith_uint256.h>
#include <chain.h>
#include <chainparams.h>
#include <consensus/amount.h>
#include <consensus/merkle.h>
#include <consensus/validation.h>
#include <key.h>
#include <pos/difficulty.h>
#include <pos/header.h>
#include <pos/kernel.h>
#include <pos/reward.h>
#include <pos/sign.h>
#include <pos/stake.h>
#include <pow.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <addresstype.h>
#include <coins.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/solver.h>
#include <signet.h>
#include <streams.h>
#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/chaintype.h>
#include <util/strencodings.h>
#include <versionbits.h>

#include <boost/test/unit_test.hpp>

#include <memory>
#include <vector>

namespace {

const Consensus::Params& MainParams()
{
    static const auto params{CreateChainParams(ArgsManager{}, ChainType::MAIN)};
    return params->GetConsensus();
}

CMutableTransaction Coinbase(CAmount value)
{
    CMutableTransaction tx;
    tx.vin.resize(1);
    tx.vin[0].prevout.SetNull();
    tx.vin[0].scriptSig = CScript{} << 1 << OP_0;
    tx.vout.resize(1);
    tx.vout[0].nValue = value;
    return tx;
}

CMutableTransaction Coinstake(const CScript& pay_to)
{
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.resize(2);
    tx.vout[0].SetNull();
    tx.vout[0].nValue = 0;
    tx.vout[1].nValue = 10 * COIN;
    tx.vout[1].scriptPubKey = pay_to;
    return tx;
}

/** Make the coinstake's kernel input reveal pubkey as a P2WPKH (witness) or
 *  P2PKH spend does (the signatures are dummies). */
void RevealKey(CMutableTransaction& tx, const CPubKey& pubkey, bool witness)
{
    const std::vector<unsigned char> sig(71, 0x30);
    if (witness) {
        tx.vin[0].scriptWitness.stack = {sig, ToByteVector(pubkey)};
    } else {
        tx.vin[0].scriptSig = CScript{} << sig << ToByteVector(pubkey);
    }
}

void RevealKey(CBlock& block, const CPubKey& pubkey, bool witness)
{
    CMutableTransaction tx{*block.vtx[1]};
    RevealKey(tx, pubkey, witness);
    block.vtx[1] = MakeTransactionRef(tx);
}

CBlock PoSBlock(const CScript& pay_to)
{
    CBlock block;
    block.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT;
    block.nTime = 1'800'000'000;
    block.vtx.push_back(MakeTransactionRef(Coinbase(0)));
    block.vtx.push_back(MakeTransactionRef(Coinstake(pay_to)));
    return block;
}

/** A chain of block indexes, PoS where pos[i] is set, spaced spacing[i] seconds. */
struct TestChain {
    std::vector<std::unique_ptr<CBlockIndex>> blocks;

    CBlockIndex* Add(bool pos, int64_t spacing, uint32_t nBits)
    {
        auto index{std::make_unique<CBlockIndex>()};
        CBlockIndex* prev{blocks.empty() ? nullptr : blocks.back().get()};
        index->pprev = prev;
        index->nHeight = prev ? prev->nHeight + 1 : 0;
        index->nTime = prev ? prev->nTime + spacing : 1'800'000'000;
        index->nVersion = VERSIONBITS_TOP_BITS | (pos ? BLOCK_VERSION_POS_BIT : 0);
        index->nBits = nBits;
        index->BuildSkip();
        blocks.push_back(std::move(index));
        return blocks.back().get();
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(deeponion_pos_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(rewards)
{
    const auto& params{MainParams()};
    const int last{params.pos.pow_last_height};
    const CAmount r0{params.pos.PosBaseReward()};
    const int halving{params.pos.pos_halving_interval};

    // PoW: flat up to the end of the PoW phase, then nothing.
    BOOST_CHECK_EQUAL(pos::GetPoWReward(1, params), params.pos.PowReward());
    BOOST_CHECK_EQUAL(pos::GetPoWReward(last, params), params.pos.PowReward());
    BOOST_CHECK_EQUAL(pos::GetPoWReward(last + 1, params), 0);

    // PoS: R0 during the PoW phase and its first halving interval, then halving.
    BOOST_CHECK_EQUAL(pos::GetPoSReward(1, params), r0);
    BOOST_CHECK_EQUAL(pos::GetPoSReward(last + 1, params), r0);
    BOOST_CHECK_EQUAL(pos::GetPoSReward(last + halving, params), r0);
    BOOST_CHECK_EQUAL(pos::GetPoSReward(last + halving + 1, params), r0 / 2);
    BOOST_CHECK_EQUAL(pos::GetPoSReward(last + 2 * halving + 1, params), r0 / 4);
    BOOST_CHECK_EQUAL(pos::GetPoSReward(last + 64 * halving + 1, params), 0);

    // Every coin ever minted (PoW phase plus every PoS block) stays within MAX_MONEY.
    CAmount total{params.pos.PowPhaseTotal()};
    for (int h{0}; h < 64; ++h) {
        total += pos::GetPoSReward(last + 1 + h * halving, params) * halving;
    }
    BOOST_CHECK_LE(total, MAX_MONEY);
    BOOST_CHECK_GT(total, MAX_MONEY - COIN);
}

BOOST_AUTO_TEST_CASE(pos_difficulty)
{
    const auto& params{MainParams()};
    const uint32_t limit{UintToArith256(params.pos.pos_limit).GetCompact()};
    const int64_t spacing{params.pos.pos_target_spacing.count()};

    TestChain chain;
    chain.Add(/*pos=*/false, 0, 0x1e01ffff);
    // The first two PoS blocks use the limit.
    BOOST_CHECK_EQUAL(pos::GetNextPoSTarget(chain.blocks.back().get(), params), limit);
    chain.Add(/*pos=*/true, spacing, limit);
    BOOST_CHECK_EQUAL(pos::GetNextPoSTarget(chain.blocks.back().get(), params), limit);
    chain.Add(/*pos=*/true, spacing, limit);

    // On target: unchanged. PoW blocks in between are skipped.
    const uint32_t mid{0x1c0fffff};
    chain.Add(/*pos=*/true, spacing, mid);
    chain.Add(/*pos=*/true, spacing, mid);
    chain.Add(/*pos=*/false, 5, 0x1e01ffff);
    BOOST_CHECK_EQUAL(pos::GetNextPoSTarget(chain.blocks.back().get(), params), mid);

    // Fast blocks make it harder, slow blocks easier, both by at most one step.
    arith_uint256 mid_target;
    mid_target.SetCompact(mid);
    chain.Add(/*pos=*/true, 1, mid);
    arith_uint256 harder;
    harder.SetCompact(pos::GetNextPoSTarget(chain.blocks.back().get(), params));
    BOOST_CHECK(harder < mid_target);
    chain.Add(/*pos=*/true, 1'000'000, mid);
    arith_uint256 easier;
    easier.SetCompact(pos::GetNextPoSTarget(chain.blocks.back().get(), params));
    BOOST_CHECK(easier > mid_target);
    // Clamped to window * spacing: ((N - 1) + 2N) / (N + 1) of the previous target.
    const int64_t n{params.pos.pos_retarget_window};
    arith_uint256 max_step{mid_target};
    max_step *= static_cast<uint64_t>(3 * n - 1);
    max_step /= static_cast<uint64_t>(n + 1);
    BOOST_CHECK_EQUAL(easier.GetCompact(), max_step.GetCompact());

    // Never easier than the limit.
    chain.Add(/*pos=*/true, 1'000'000, limit);
    BOOST_CHECK_EQUAL(pos::GetNextPoSTarget(chain.blocks.back().get(), params), limit);

    // Regtest keeps the limit.
    const auto regtest{CreateChainParams(ArgsManager{}, ChainType::REGTEST)};
    const auto& reg{regtest->GetConsensus()};
    BOOST_CHECK_EQUAL(pos::GetNextPoSTarget(chain.blocks.back().get(), reg), UintToArith256(reg.pos.pos_limit).GetCompact());
}

BOOST_AUTO_TEST_CASE(pow_difficulty_ignores_pos_blocks)
{
    const auto& params{MainParams()};
    const int interval{static_cast<int>(params.DifficultyAdjustmentInterval())};
    TestChain chain;
    // (BIP94: the retarget starts from the first block of the window, here this one.)
    chain.Add(/*pos=*/false, 0, 0x1d7fffff);
    // A PoW block keeps the last PoW block's nBits, whatever the PoS blocks carry.
    chain.Add(/*pos=*/false, 60, 0x1d7fffff);
    chain.Add(/*pos=*/true, 60, 0x1c00ffff);
    chain.Add(/*pos=*/true, 60, 0x1c00ffff);
    BOOST_CHECK_EQUAL(pos::GetNextPoWTarget(chain.blocks.back().get(), params), 0x1d7fffffU);
    CBlockHeader pow_header;
    pow_header.nVersion = VERSIONBITS_TOP_BITS;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(chain.blocks.back().get(), &pow_header, params), 0x1d7fffffU);
    CBlockHeader pos_header;
    pos_header.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(chain.blocks.back().get(), &pos_header, params), 0x1c00ffffU);

    // At the retarget, twice as slow as expected halves the difficulty.
    while (chain.blocks.back()->nHeight < interval - 1) {
        chain.Add(/*pos=*/false, 2 * params.nPowTargetSpacing, 0x1d7fffff);
    }
    // The first block's time is the start of the window: one block took no time.
    arith_uint256 expected;
    expected.SetCompact(0x1d7fffff);
    expected *= static_cast<uint64_t>(chain.blocks.back()->GetBlockTime() - chain.blocks.front()->GetBlockTime());
    expected /= static_cast<uint64_t>(params.nPowTargetTimespan);
    BOOST_CHECK_EQUAL(pos::GetNextPoWTarget(chain.blocks.back().get(), params), expected.GetCompact());
}

BOOST_AUTO_TEST_CASE(presync_difficulty_transitions)
{
    const auto& params{MainParams()};
    const uint32_t limit{UintToArith256(params.pos.pos_limit).GetCompact()};

    // The first PoS block uses the limit; nothing easier than the limit, ever.
    BOOST_CHECK(pos::PermittedPoSTransition(params, std::nullopt, limit));
    BOOST_CHECK(!pos::PermittedPoSTransition(params, std::nullopt, 0x1c0fffff));
    BOOST_CHECK(!pos::PermittedPoSTransition(params, limit, 0x1e00ffff));
    BOOST_CHECK(!pos::PermittedPoSTransition(params, limit, 0));

    // Every target GetNextPoSTarget can produce is permitted; one step past its bounds is not.
    const uint32_t mid{0x1c0fffff};
    for (const int64_t spacing : {int64_t{-5}, int64_t{0}, int64_t{1}, int64_t{60}, int64_t{600}, int64_t{1'200}, int64_t{1'000'000}}) {
        TestChain chain;
        chain.Add(/*pos=*/false, 0, 0x1e01ffff);
        chain.Add(/*pos=*/true, 60, mid);
        chain.Add(/*pos=*/true, spacing, mid);
        const uint32_t next{pos::GetNextPoSTarget(chain.blocks.back().get(), params)};
        BOOST_TEST_CONTEXT("spacing=" << spacing) { BOOST_CHECK(pos::PermittedPoSTransition(params, mid, next)); }
    }
    const int64_t n{params.pos.pos_retarget_window};
    arith_uint256 old;
    old.SetCompact(mid);
    arith_uint256 too_hard{old};
    too_hard *= static_cast<uint64_t>(n - 1);
    too_hard /= static_cast<uint64_t>(n + 1);
    too_hard /= 2;
    BOOST_CHECK(!pos::PermittedPoSTransition(params, mid, too_hard.GetCompact()));
    arith_uint256 too_easy{old};
    too_easy *= static_cast<uint64_t>(3 * n);
    too_easy /= static_cast<uint64_t>(n + 1);
    BOOST_CHECK(!pos::PermittedPoSTransition(params, mid, too_easy.GetCompact()));

    // Regtest keeps the limit.
    const auto regtest{CreateChainParams(ArgsManager{}, ChainType::REGTEST)};
    const uint32_t reg_limit{UintToArith256(regtest->GetConsensus().pos.pos_limit).GetCompact()};
    BOOST_CHECK(pos::PermittedPoSTransition(regtest->GetConsensus(), reg_limit, reg_limit));
    BOOST_CHECK(!pos::PermittedPoSTransition(regtest->GetConsensus(), reg_limit, 0x1f7fffff));

    // The checker follows each kind separately: PoW headers in between do not
    // reset the PoS target, and PoS headers do not change the PoW one.
    TestChain chain;
    chain.Add(/*pos=*/false, 0, 0x1d7fffff);
    chain.Add(/*pos=*/true, 60, mid);
    pos::DifficultyTransitionChecker checker{params, *chain.blocks.back()};
    CBlockHeader pow_header;
    pow_header.nVersion = VERSIONBITS_TOP_BITS;
    pow_header.nBits = 0x1d7fffff;
    CBlockHeader pos_header;
    pos_header.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT;
    pos_header.nBits = mid;
    BOOST_CHECK(checker.Check(pow_header, 2));
    BOOST_CHECK(checker.Check(pos_header, 3));
    BOOST_CHECK(checker.Check(pow_header, 4));
    pow_header.nBits = 0x1d00ffff; // a PoW change off a retarget height
    BOOST_CHECK(!checker.Check(pow_header, 5));
    pos_header.nBits = limit; // far easier than the last PoS header
    BOOST_CHECK(!checker.Check(pos_header, 5));
}

BOOST_AUTO_TEST_CASE(modifier_and_kernel)
{
    const auto& params{MainParams()};
    CKey key{GenerateRandomKey()};
    const CScript script{GetScriptForRawPubKey(key.GetPubKey())};
    CBlock pos_block{PoSBlock(script)};
    CBlock pow_block{pos_block};
    pow_block.nVersion = VERSIONBITS_TOP_BITS;

    // PoS: the kernel's txid; PoW: the block hash. Chained through the previous modifier.
    const uint256 prev{uint256::ONE};
    BOOST_CHECK_EQUAL(pos::ComputeStakeModifier(prev, pos_block), (HashWriter{} << prev << uint256::ONE).GetHash());
    BOOST_CHECK_EQUAL(pos::ComputeStakeModifier(prev, pow_block), (HashWriter{} << prev << pow_block.GetHash()).GetHash());
    BOOST_CHECK(pos::ComputeStakeModifier(uint256::ZERO, pos_block) != pos::ComputeStakeModifier(prev, pos_block));
    // A PoS block's modifier does not depend on its timestamp, so it cannot be ground.
    CBlock later{pos_block};
    later.nTime += 16;
    BOOST_CHECK_EQUAL(pos::ComputeStakeModifier(prev, later), pos::ComputeStakeModifier(prev, pos_block));

    // Kernel: H(modifier || prevout.hash || prevout.n || time).
    const COutPoint prevout{Txid::FromUint256(uint256::ONE), 3};
    const uint256 kernel{pos::ComputeKernelHash(prev, prevout, 1'800'000'000)};
    BOOST_CHECK_EQUAL(kernel, (HashWriter{} << prev << prevout.hash << uint32_t{3} << uint32_t{1'800'000'000}).GetHash());
    BOOST_CHECK(kernel != pos::ComputeKernelHash(prev, prevout, 1'800'000'016));

    // The target scales with the amount staked: kernel / amount <= target.
    const uint32_t limit{UintToArith256(params.pos.pos_limit).GetCompact()};
    const uint256 small{ArithToUint256(arith_uint256{1} << 200)};
    BOOST_CHECK(pos::CheckKernelTarget(small, 1, limit, params));
    const uint256 big{ArithToUint256(arith_uint256{1} << 250)};
    BOOST_CHECK(!pos::CheckKernelTarget(big, 1, limit, params));
    BOOST_CHECK(pos::CheckKernelTarget(big, CAmount{1} << 40, limit, params));
    BOOST_CHECK(!pos::CheckKernelTarget(small, 0, limit, params));
    // A target above the limit, negative or overflowing never passes.
    BOOST_CHECK(!pos::CheckKernelTarget(small, COIN, 0x207fffff, params));
    BOOST_CHECK(!pos::CheckKernelTarget(small, COIN, 0x1d800000, params));
    BOOST_CHECK(!pos::CheckKernelTarget(small, COIN, 0xff123456, params));
}

BOOST_AUTO_TEST_CASE(coinstake_shape)
{
    const CScript script{CScript{} << OP_TRUE};
    BOOST_CHECK(CTransaction{Coinstake(script)}.IsCoinStake());
    BOOST_CHECK(!CTransaction{Coinstake(script)}.IsCoinBase());
    BOOST_CHECK(!CTransaction{Coinbase(COIN)}.IsCoinStake());

    CMutableTransaction one_output{Coinstake(script)};
    one_output.vout.resize(1);
    BOOST_CHECK(!CTransaction{one_output}.IsCoinStake());
    CMutableTransaction marker_value{Coinstake(script)};
    marker_value.vout[0].nValue = 1;
    BOOST_CHECK(!CTransaction{marker_value}.IsCoinStake());
    CMutableTransaction marker_script{Coinstake(script)};
    marker_script.vout[0].scriptPubKey = script;
    BOOST_CHECK(!CTransaction{marker_script}.IsCoinStake());
    CMutableTransaction no_inputs{Coinstake(script)};
    no_inputs.vin.clear();
    BOOST_CHECK(!CTransaction{no_inputs}.IsCoinStake());

    // DeepOnion: no P2PK, whose output shows its key (spec 3.10).
    BOOST_CHECK(!pos::IsStakeScript(GetScriptForRawPubKey(GenerateRandomKey().GetPubKey())));
    BOOST_CHECK(pos::IsStakeScript(GetScriptForDestination(PKHash{GenerateRandomKey().GetPubKey()})));
    BOOST_CHECK(pos::IsStakeScript(GetScriptForDestination(WitnessV0KeyHash{GenerateRandomKey().GetPubKey()})));
    // DeepOnion: P2TR for cold staking; the block signature then needs a cold-staking leaf.
    BOOST_CHECK(pos::IsStakeScript(GetScriptForDestination(WitnessV1Taproot{XOnlyPubKey{GenerateRandomKey().GetPubKey()}})));
    BOOST_CHECK(!pos::IsStakeScript(GetScriptForDestination(ScriptHash{script})));
    BOOST_CHECK(!pos::IsStakeScript(script));
}

BOOST_AUTO_TEST_CASE(block_signature)
{
    for (const bool compressed : {true, false}) {
        CKey key;
        key.MakeNewKey(compressed);
        const CPubKey pubkey{key.GetPubKey()};
        // The signer is the key the kernel input reveals, whatever the coinstake pays to.
        for (const bool witness : {false, true}) {
            BOOST_TEST_CONTEXT("compressed=" << compressed << " witness=" << witness)
            {
                CBlock block{PoSBlock(CScript{} << OP_TRUE)};
                BOOST_CHECK(!pos::CheckBlockSignature(block));
                RevealKey(block, pubkey, witness);
                const auto signer{pos::GetKernelSigner(block.vtx[1]->vin[0])};
                BOOST_REQUIRE(signer);
                BOOST_CHECK(signer->type == (witness ? pos::KernelSigner::Type::WPKH : pos::KernelSigner::Type::PKH));
                BOOST_CHECK(signer->pubkey == pubkey);
                BOOST_CHECK(!pos::CheckBlockSignature(block));
                BOOST_CHECK(pos::SignBlock(block, key));
                BOOST_CHECK_EQUAL(block.vchBlockSig.size(), CPubKey::COMPACT_SIGNATURE_SIZE);
                BOOST_CHECK(pos::CheckBlockSignature(block));
                BlockValidationState state;
                BOOST_CHECK(pos::CheckBlock(block, state, /*check_signature=*/true));

                // Another key, a changed header or a changed signature fail.
                CBlock other{block};
                BOOST_CHECK(pos::SignBlock(other, GenerateRandomKey()));
                BOOST_CHECK(!pos::CheckBlockSignature(other));
                CBlock changed{block};
                changed.nNonce ^= 1;
                BOOST_CHECK(!pos::CheckBlockSignature(changed));
                CBlock flipped{block};
                flipped.vchBlockSig[10] ^= 1;
                BOOST_CHECK(!pos::CheckBlockSignature(flipped));
                BlockValidationState bad_state;
                BOOST_CHECK(!pos::CheckBlock(other, bad_state, /*check_signature=*/true));
                BOOST_CHECK_EQUAL(bad_state.GetRejectReason(), "bad-blk-signature");
                // The hash does not commit to the signature: never mark the block invalid.
                BOOST_CHECK(bad_state.GetResult() == BlockValidationResult::BLOCK_MUTATED);
                BlockValidationState unchecked;
                BOOST_CHECK(pos::CheckBlock(other, unchecked, /*check_signature=*/false));
            }
        }
    }

    // Kernel inputs that reveal no signer.
    const CKey key{GenerateRandomKey()};
    const std::vector<unsigned char> sig(71, 0x30);
    auto signs{[&](const CScript& script_sig, const std::vector<std::vector<unsigned char>>& stack) {
        CBlock block{PoSBlock(CScript{} << OP_TRUE)};
        CMutableTransaction tx{*block.vtx[1]};
        tx.vin[0].scriptSig = script_sig;
        tx.vin[0].scriptWitness.stack = stack;
        block.vtx[1] = MakeTransactionRef(tx);
        BOOST_CHECK(pos::SignBlock(block, key));
        return pos::CheckBlockSignature(block);
    }};
    BOOST_CHECK(signs(CScript{} << sig << ToByteVector(key.GetPubKey()), {}));
    BOOST_CHECK(!signs(CScript{} << sig, {}));                                              // P2PK
    BOOST_CHECK(!signs(CScript{} << sig << ToByteVector(key.GetPubKey()) << OP_DROP, {}));  // not push-only
    BOOST_CHECK(!signs(CScript{} << sig << OP_1, {}));                                      // no key
    BOOST_CHECK(!signs(CScript{} << sig << ToByteVector(key.GetPubKey()), {sig}));          // both
    BOOST_CHECK(!signs(CScript{}, {}));
    BOOST_CHECK(!signs(CScript{}, {std::vector<unsigned char>(64, 1)}));                    // taproot key path
    BOOST_CHECK(!signs(CScript{}, {sig, std::vector<unsigned char>(32, 2)}));               // not a key

    // A PoW block has no signature to check.
    CBlock pow{PoSBlock(CScript{} << OP_TRUE)};
    RevealKey(pow, key.GetPubKey(), /*witness=*/true);
    BOOST_CHECK(pos::SignBlock(pow, key));
    pow.nVersion = VERSIONBITS_TOP_BITS;
    BOOST_CHECK(!pos::CheckBlockSignature(pow));
}

// The kernel's signer must belong to its script; non-cold stakes pay anywhere.
BOOST_AUTO_TEST_CASE(coinstake_kernel_signer)
{
    const CKey key{GenerateRandomKey()};
    const CKey other{GenerateRandomKey()};
    const CScript pkh{GetScriptForDestination(PKHash{key.GetPubKey()})};
    const CScript wpkh{GetScriptForDestination(WitnessV0KeyHash{key.GetPubKey()})};
    const CScript fresh{GetScriptForDestination(WitnessV0KeyHash{other.GetPubKey()})};
    const COutPoint kernel{Txid::FromUint256(uint256::ONE), 0};

    auto check{[&](const CScript& kernel_script, const CPubKey& revealed, bool witness, const CScript& pay_to) {
        CCoinsViewCache view{&CoinsViewEmpty::Get()};
        view.AddCoin(kernel, Coin{CTxOut{10 * COIN, kernel_script}, /*nHeightIn=*/1, /*fCoinBaseIn=*/false}, /*possible_overwrite=*/false);
        CMutableTransaction tx{Coinstake(pay_to)};
        RevealKey(tx, revealed, witness);
        TxValidationState state;
        CAmount value_in;
        pos::CheckCoinStake(CTransaction{tx}, state, view, /*nHeight=*/200, value_in);
        return state.IsValid() ? std::string{} : state.GetRejectReason();
    }};
    BOOST_CHECK_EQUAL(check(wpkh, key.GetPubKey(), /*witness=*/true, wpkh), "");
    BOOST_CHECK_EQUAL(check(wpkh, key.GetPubKey(), /*witness=*/true, fresh), "");
    BOOST_CHECK_EQUAL(check(pkh, key.GetPubKey(), /*witness=*/false, fresh), "");
    BOOST_CHECK_EQUAL(check(wpkh, other.GetPubKey(), /*witness=*/true, wpkh), "bad-cs-kernel-signer");
    BOOST_CHECK_EQUAL(check(pkh, other.GetPubKey(), /*witness=*/false, pkh), "bad-cs-kernel-signer");
    BOOST_CHECK_EQUAL(check(wpkh, key.GetPubKey(), /*witness=*/false, wpkh), "bad-cs-kernel-signer");
    BOOST_CHECK_EQUAL(check(pkh, key.GetPubKey(), /*witness=*/true, pkh), "bad-cs-kernel-signer");
    BOOST_CHECK_EQUAL(check(GetScriptForRawPubKey(key.GetPubKey()), key.GetPubKey(), /*witness=*/false, fresh), "bad-cs-script-type");
}

BOOST_AUTO_TEST_CASE(block_structure)
{
    const CKey key{GenerateRandomKey()};
    const CScript script{GetScriptForRawPubKey(key.GetPubKey())};
    auto check{[&](const CBlock& block) {
        BlockValidationState state;
        pos::CheckBlock(block, state, /*check_signature=*/false);
        return state.IsValid() ? std::string{} : state.GetRejectReason();
    }};

    BOOST_CHECK_EQUAL(check(PoSBlock(script)), "");

    CBlock no_coinstake{PoSBlock(script)};
    no_coinstake.vtx.pop_back();
    BOOST_CHECK_EQUAL(check(no_coinstake), "bad-cs-missing");

    CBlock paid_coinbase{PoSBlock(script)};
    paid_coinbase.vtx[0] = MakeTransactionRef(Coinbase(1));
    BOOST_CHECK_EQUAL(check(paid_coinbase), "bad-cb-pos-value");

    CBlock two_coinstakes{PoSBlock(script)};
    two_coinstakes.vtx.push_back(two_coinstakes.vtx[1]);
    BOOST_CHECK_EQUAL(check(two_coinstakes), "bad-cs-position");

    // A PoW block may not carry a coinstake, and may pay its coinbase.
    CBlock pow{PoSBlock(script)};
    pow.nVersion = VERSIONBITS_TOP_BITS;
    pow.vtx[0] = MakeTransactionRef(Coinbase(50 * COIN));
    BOOST_CHECK_EQUAL(check(pow), "bad-cs-position");
    pow.vtx.pop_back();
    BOOST_CHECK_EQUAL(check(pow), "");
}

BOOST_AUTO_TEST_CASE(contextual_header)
{
    const auto& params{MainParams()};
    const int last{params.pos.pow_last_height};
    auto check{[&](bool pos, uint32_t time, int height, int fork_depth) {
        CBlockHeader header;
        header.nVersion = VERSIONBITS_TOP_BITS | (pos ? BLOCK_VERSION_POS_BIT : 0);
        header.nTime = time;
        BlockValidationState state;
        pos::ContextualCheckHeader(header, height, fork_depth, params, state);
        return state.IsValid() ? std::string{} : state.GetRejectReason();
    }};

    // PoW ends at pow_last_height; PoS is valid throughout.
    BOOST_CHECK_EQUAL(check(false, 1'800'000'001, last, 0), "");
    BOOST_CHECK_EQUAL(check(false, 1'800'000'001, last + 1, 0), "bad-pow-height");
    BOOST_CHECK_EQUAL(check(true, 1'800'000'000, 1, 0), "");
    BOOST_CHECK_EQUAL(check(true, 1'800'000'000, last + 1, 0), "");

    // PoS timestamps are multiples of 16 seconds on mainnet.
    BOOST_CHECK_EQUAL(1'800'000'000 % 16, 0);
    BOOST_CHECK_EQUAL(check(true, 1'800'000'001, last + 1, 0), "bad-pos-time-mask");
    BOOST_CHECK_EQUAL(check(true, 1'800'000'016, last + 1, 0), "");

    // No fork deeper than max_reorg_depth.
    const int depth{params.pos.max_reorg_depth};
    BOOST_CHECK_EQUAL(check(true, 1'800'000'000, last + 1, depth), "");
    BOOST_CHECK_EQUAL(check(true, 1'800'000'000, last + 1, depth + 1), "bad-fork-too-deep");
    BOOST_CHECK_EQUAL(check(false, 1'800'000'001, last, depth + 1), "bad-fork-too-deep");
}

// Signet (custom challenges only): the block solution goes in the coinbase's
// witness commitment and commits to the block without the PoS signature, which
// is made last, over the final block hash.
BOOST_AUTO_TEST_CASE(signet_pos_block)
{
    const CKey signer{GenerateRandomKey()};
    const CScript challenge{GetScriptForRawPubKey(signer.GetPubKey())};
    ArgsManager args;
    args.ForceSetArg("-signetchallenge", HexStr(challenge));
    const auto signet{CreateChainParams(args, ChainType::SIGNET)};
    const auto& consensus{signet->GetConsensus()};

    const CKey staker{GenerateRandomKey()};
    CBlock block{PoSBlock(GetScriptForDestination(WitnessV0KeyHash{staker.GetPubKey()}))};
    RevealKey(block, staker.GetPubKey(), /*witness=*/true);
    // Witness commitment in the zero-value coinbase.
    CMutableTransaction coinbase{*block.vtx[0]};
    coinbase.vin[0].scriptWitness.stack = {std::vector<unsigned char>(32, 0)};
    block.vtx[0] = MakeTransactionRef(coinbase);
    const uint256 witness_root{BlockWitnessMerkleRoot(block)};
    const uint256 commitment{(HashWriter{} << witness_root << uint256::ZERO).GetHash()};
    std::vector<unsigned char> commitment_data{0xaa, 0x21, 0xa9, 0xed};
    commitment_data.insert(commitment_data.end(), commitment.begin(), commitment.end());
    coinbase.vout.emplace_back(0, CScript{} << OP_RETURN << commitment_data);
    block.vtx[0] = MakeTransactionRef(coinbase);
    block.hashMerkleRoot = BlockMerkleRoot(block);

    // Without a solution the challenge fails.
    BOOST_CHECK(!CheckSignetBlockSolution(block, consensus));

    // Sign the signet transaction (over the block with an empty solution section,
    // as contrib/signet/miner does) and put the solution in the commitment.
    const std::vector<unsigned char> signet_header{0xec, 0xc7, 0xda, 0xa2};
    CMutableTransaction placeholder_cb{coinbase};
    placeholder_cb.vout.back().scriptPubKey << signet_header;
    CBlock placeholder{block};
    placeholder.vtx[0] = MakeTransactionRef(placeholder_cb);
    const auto signet_txs{SignetTxs::Create(placeholder, challenge)};
    BOOST_REQUIRE(signet_txs);
    const uint256 sighash{SignatureHash(challenge, signet_txs->m_to_sign, 0, SIGHASH_ALL, 0, SigVersion::BASE)};
    std::vector<unsigned char> sig;
    BOOST_REQUIRE(signer.Sign(sighash, sig));
    sig.push_back(SIGHASH_ALL);
    std::vector<unsigned char> solution{signet_header};
    VectorWriter{solution, solution.size()} << (CScript{} << sig) << std::vector<std::vector<unsigned char>>{};
    coinbase.vout.back().scriptPubKey << solution;
    block.vtx[0] = MakeTransactionRef(coinbase);
    block.hashMerkleRoot = BlockMerkleRoot(block);
    BOOST_CHECK(CheckSignetBlockSolution(block, consensus));
    BOOST_CHECK_EQUAL(BlockWitnessMerkleRoot(block), witness_root);

    // The PoS signature comes last: one made before the solution was added is invalid.
    BOOST_CHECK(pos::SignBlock(block, staker));
    BOOST_CHECK(pos::CheckBlockSignature(block));
    BOOST_CHECK(CheckSignetBlockSolution(block, consensus));
    BlockValidationState state;
    BOOST_CHECK(pos::CheckBlock(block, state, /*check_signature=*/true));

    CBlock unsolved{block};
    CMutableTransaction unsolved_cb{*block.vtx[0]};
    unsolved_cb.vout.back().scriptPubKey = CScript{} << OP_RETURN << commitment_data;
    unsolved.vtx[0] = MakeTransactionRef(unsolved_cb);
    unsolved.hashMerkleRoot = BlockMerkleRoot(unsolved);
    BOOST_CHECK(pos::SignBlock(unsolved, staker));
    BOOST_CHECK(!CheckSignetBlockSolution(unsolved, consensus));
    unsolved.vtx = block.vtx;
    unsolved.hashMerkleRoot = block.hashMerkleRoot;
    BOOST_CHECK(!pos::CheckBlockSignature(unsolved));
}

BOOST_AUTO_TEST_SUITE_END()
