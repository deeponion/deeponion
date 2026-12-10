// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

// DeepOnion: cold staking (doc/deeponion-consensus-spec.md, section 3.8):
// OP_COINSTAKEVERIFY, the stake() descriptor, signing and the block signature.
// Wallet staking and delegation are covered by test/functional/deeponion_staking.py.

#include <addresstype.h>
#include <coins.h>
#include <consensus/validation.h>
#include <key.h>
#include <key_io.h>
#include <policy/policy.h>
#include <pos/coldstake.h>
#include <pos/sign.h>
#include <pos/stake.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/descriptor.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/script_error.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>
#include <util/strencodings.h>
#include <versionbits.h>

#include <boost/test/unit_test.hpp>

#include <vector>

namespace {

constexpr CAmount AMOUNT{50 * COIN};

struct ColdStake {
    CKey owner{GenerateRandomKey()};
    CKey staker{GenerateRandomKey()};
    CScript leaf{pos::GetColdStakeLeaf(XOnlyPubKey{staker.GetPubKey()})};
    mutable TaprootBuilder builder; // GetSpendData() is not const
    CScript script;

    ColdStake()
    {
        builder.Add(0, leaf, TAPROOT_LEAF_TAPSCRIPT).Finalize(XOnlyPubKey{owner.GetPubKey()});
        script = GetScriptForDestination(builder.GetOutput());
    }

    std::vector<unsigned char> Control() const
    {
        return *builder.GetSpendData().scripts.at({std::vector<unsigned char>(leaf.begin(), leaf.end()), TAPROOT_LEAF_TAPSCRIPT}).begin();
    }

    /** A provider with the given private keys and the tree. */
    FlatSigningProvider Provider(bool with_owner, bool with_staker) const
    {
        FlatSigningProvider provider;
        if (with_owner) provider.keys[owner.GetPubKey().GetID()] = owner;
        if (with_staker) provider.keys[staker.GetPubKey().GetID()] = staker;
        provider.tr_trees[builder.GetOutput()] = builder;
        return provider;
    }

    /** A transaction spending the cold-staking output: a coinstake (paying it
     *  back) or an ordinary payment. */
    CMutableTransaction Spend(bool coinstake) const
    {
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        if (coinstake) tx.vout.emplace_back(0, CScript{});
        tx.vout.emplace_back(AMOUNT + COIN, script);
        if (!coinstake) tx.vout.emplace_back(0, CScript{} << OP_RETURN);
        return tx;
    }

    /** Sign input 0 through the cold-staking leaf with the staker key,
     *  whatever the transaction. */
    void SignLeaf(CMutableTransaction& tx, const CKey& key) const
    {
        PrecomputedTransactionData txdata;
        txdata.Init(tx, {CTxOut{AMOUNT, script}}, /*force=*/true);
        const uint256 leaf_hash{ComputeTapleafHash(TAPROOT_LEAF_TAPSCRIPT, leaf)};
        FlatSigningProvider provider;
        provider.keys[key.GetPubKey().GetID()] = key;
        std::vector<unsigned char> sig;
        BOOST_REQUIRE(MutableTransactionSignatureCreator(tx, 0, AMOUNT, &txdata, {})
                          .CreateSchnorrSig(provider, sig, XOnlyPubKey{key.GetPubKey()}, &leaf_hash, nullptr, SigVersion::TAPSCRIPT));
        tx.vin[0].scriptWitness.stack = {sig, std::vector<unsigned char>(leaf.begin(), leaf.end()), Control()};
    }

    ScriptError Verify(const CMutableTransaction& tx) const
    {
        PrecomputedTransactionData txdata;
        txdata.Init(tx, {CTxOut{AMOUNT, script}}, /*force=*/true);
        ScriptError error;
        VerifyScript(tx.vin[0].scriptSig, script, &tx.vin[0].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS,
                     MutableTransactionSignatureChecker(&tx, 0, AMOUNT, txdata, MissingDataBehavior::FAIL), &error);
        return error;
    }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(deeponion_coldstake_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(leaf_script)
{
    const XOnlyPubKey key{GenerateRandomKey().GetPubKey()};
    const CScript leaf{pos::GetColdStakeLeaf(key)};
    BOOST_CHECK_EQUAL(leaf.size(), pos::COLD_STAKE_LEAF_SIZE);
    BOOST_CHECK(pos::MatchColdStakeLeaf(leaf) == key);
    BOOST_CHECK(!pos::MatchColdStakeLeaf(CScript{} << ToByteVector(key) << OP_CHECKSIG));
    BOOST_CHECK(!IsOpSuccess(OP_COINSTAKEVERIFY));
    BOOST_CHECK(IsOpSuccess(static_cast<opcodetype>(OP_COINSTAKEVERIFY + 1)));
    BOOST_CHECK_EQUAL(GetOpName(OP_COINSTAKEVERIFY), "OP_COINSTAKEVERIFY");
}

BOOST_AUTO_TEST_CASE(coinstakeverify)
{
    const ColdStake cs;

    // The staker can spend through the leaf only in a coinstake.
    CMutableTransaction coinstake{cs.Spend(/*coinstake=*/true)};
    cs.SignLeaf(coinstake, cs.staker);
    BOOST_CHECK_EQUAL(cs.Verify(coinstake), SCRIPT_ERR_OK);

    CMutableTransaction payment{cs.Spend(/*coinstake=*/false)};
    cs.SignLeaf(payment, cs.staker);
    BOOST_CHECK_EQUAL(cs.Verify(payment), SCRIPT_ERR_COINSTAKEVERIFY);

    // Another key cannot use the leaf.
    CMutableTransaction forged{cs.Spend(/*coinstake=*/true)};
    cs.SignLeaf(forged, cs.owner);
    BOOST_CHECK_EQUAL(cs.Verify(forged), SCRIPT_ERR_SCHNORR_SIG);

    // The owner spends through the key path, in any transaction.
    CMutableTransaction owner_spend{cs.Spend(/*coinstake=*/false)};
    PrecomputedTransactionData txdata;
    txdata.Init(owner_spend, {CTxOut{AMOUNT, cs.script}}, /*force=*/true);
    SignatureData sigdata;
    BOOST_CHECK(ProduceSignature(cs.Provider(/*with_owner=*/true, /*with_staker=*/false),
                                 MutableTransactionSignatureCreator(owner_spend, 0, AMOUNT, &txdata, {}), cs.script, sigdata));
    UpdateInput(owner_spend.vin[0], sigdata);
    BOOST_CHECK_EQUAL(owner_spend.vin[0].scriptWitness.stack.size(), 1U);
    BOOST_CHECK_EQUAL(cs.Verify(owner_spend), SCRIPT_ERR_OK);

    // Outside tapscript the opcode is invalid.
    const CScript witness_script{CScript{} << OP_COINSTAKEVERIFY << OP_TRUE};
    const CScript p2wsh{GetScriptForDestination(WitnessV0ScriptHash{witness_script})};
    CMutableTransaction v0{cs.Spend(/*coinstake=*/true)};
    v0.vin[0].scriptWitness.stack = {std::vector<unsigned char>(witness_script.begin(), witness_script.end())};
    PrecomputedTransactionData v0data;
    v0data.Init(v0, {CTxOut{AMOUNT, p2wsh}}, /*force=*/true);
    ScriptError error;
    BOOST_CHECK(!VerifyScript(CScript{}, p2wsh, &v0.vin[0].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS,
                              MutableTransactionSignatureChecker(&v0, 0, AMOUNT, v0data, MissingDataBehavior::FAIL), &error));
    BOOST_CHECK_EQUAL(error, SCRIPT_ERR_BAD_OPCODE);
}

BOOST_AUTO_TEST_CASE(sign_through_leaf)
{
    const ColdStake cs;
    // With only the staker key, the signer uses the leaf; the result is valid in a coinstake.
    CMutableTransaction coinstake{cs.Spend(/*coinstake=*/true)};
    PrecomputedTransactionData txdata;
    txdata.Init(coinstake, {CTxOut{AMOUNT, cs.script}}, /*force=*/true);
    SignatureData sigdata;
    BOOST_CHECK(ProduceSignature(cs.Provider(/*with_owner=*/false, /*with_staker=*/true),
                                 MutableTransactionSignatureCreator(coinstake, 0, AMOUNT, &txdata, {}), cs.script, sigdata));
    UpdateInput(coinstake.vin[0], sigdata);
    BOOST_CHECK_EQUAL(coinstake.vin[0].scriptWitness.stack.size(), 3U);
    const auto signer{pos::GetKernelSigner(coinstake.vin[0])};
    BOOST_REQUIRE(signer);
    BOOST_CHECK(signer->type == pos::KernelSigner::Type::COLD);
    BOOST_CHECK(signer->xonly == XOnlyPubKey{cs.staker.GetPubKey()});
    BOOST_CHECK_EQUAL(cs.Verify(coinstake), SCRIPT_ERR_OK);

    // ...but not in a payment, where signing fails.
    CMutableTransaction payment{cs.Spend(/*coinstake=*/false)};
    PrecomputedTransactionData payment_data;
    payment_data.Init(payment, {CTxOut{AMOUNT, cs.script}}, /*force=*/true);
    SignatureData payment_sigdata;
    BOOST_CHECK(!ProduceSignature(cs.Provider(/*with_owner=*/false, /*with_staker=*/true),
                                  MutableTransactionSignatureCreator(payment, 0, AMOUNT, &payment_data, {}), cs.script, payment_sigdata));
}

// The wallet's layout, tr(NUMS_H,{pk(OWNER),stake(STAKER)}): no key path, so the
// owner's key stays off chain until they spend through their leaf.
BOOST_AUTO_TEST_CASE(nums_owner_leaf)
{
    const CKey owner{GenerateRandomKey()};
    const CKey staker{GenerateRandomKey()};
    FlatSigningProvider keys;
    std::string error;
    auto descs{Parse(strprintf("tr(%s,{pk(%s),stake(%s)})", HexStr(XOnlyPubKey::NUMS_H), EncodeSecret(owner), EncodeSecret(staker)),
                     keys, error, /*require_checksum=*/false)};
    BOOST_REQUIRE_MESSAGE(descs.size() == 1, error);
    std::vector<CScript> scripts;
    FlatSigningProvider out;
    BOOST_REQUIRE(descs[0]->Expand(0, keys, scripts, out));
    const CScript script{scripts.at(0)};
    out.Merge(FlatSigningProvider{keys});

    auto sign{[&](bool coinstake, const FlatSigningProvider& provider) {
        CMutableTransaction tx;
        tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
        if (coinstake) tx.vout.emplace_back(0, CScript{});
        tx.vout.emplace_back(AMOUNT, script);
        PrecomputedTransactionData txdata;
        txdata.Init(tx, {CTxOut{AMOUNT, script}}, /*force=*/true);
        SignatureData sigdata;
        if (!ProduceSignature(provider, MutableTransactionSignatureCreator(tx, 0, AMOUNT, &txdata, {}), script, sigdata)) return std::optional<CMutableTransaction>{};
        UpdateInput(tx.vin[0], sigdata);
        ScriptError serror;
        BOOST_CHECK(VerifyScript(tx.vin[0].scriptSig, script, &tx.vin[0].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS,
                                 MutableTransactionSignatureChecker(&tx, 0, AMOUNT, txdata, MissingDataBehavior::FAIL), &serror));
        return std::optional{tx};
    }};
    FlatSigningProvider staker_only{out};
    staker_only.keys.erase(owner.GetPubKey().GetID());
    FlatSigningProvider owner_only{out};
    owner_only.keys.erase(staker.GetPubKey().GetID());

    // The owner spends through pk(OWNER): three witness items, no cold-staking signer.
    const auto payment{sign(/*coinstake=*/false, owner_only)};
    BOOST_REQUIRE(payment);
    BOOST_CHECK_EQUAL(payment->vin[0].scriptWitness.stack.size(), 3U);
    BOOST_CHECK(!pos::GetKernelSigner(payment->vin[0]));
    // Holding both keys (delegated to a key of their own), a payment still uses
    // the owner's leaf, never the cold-staking one.
    const auto both{sign(/*coinstake=*/false, out)};
    BOOST_REQUIRE(both);
    BOOST_CHECK(both->vin[0].scriptWitness.stack[1] == payment->vin[0].scriptWitness.stack[1]);
    // The staker cannot pay, only stake.
    BOOST_CHECK(!sign(/*coinstake=*/false, staker_only));
    const auto coinstake{sign(/*coinstake=*/true, staker_only)};
    BOOST_REQUIRE(coinstake);
    const auto signer{pos::GetKernelSigner(coinstake->vin[0])};
    BOOST_REQUIRE(signer);
    BOOST_CHECK(signer->type == pos::KernelSigner::Type::COLD);
    BOOST_CHECK(signer->xonly == XOnlyPubKey{staker.GetPubKey()});
}

BOOST_AUTO_TEST_CASE(descriptor)
{
    // The wallet's layout parses, expands and infers back too.
    {
        const ColdStake keys_of;
        const std::string nums{strprintf("tr(%s,{pk(%s),stake(%s)})", HexStr(XOnlyPubKey::NUMS_H),
                                         HexStr(XOnlyPubKey{keys_of.owner.GetPubKey()}), HexStr(XOnlyPubKey{keys_of.staker.GetPubKey()}))};
        FlatSigningProvider keys;
        std::string error;
        auto descs{Parse(nums, keys, error, /*require_checksum=*/false)};
        BOOST_REQUIRE_MESSAGE(descs.size() == 1, error);
        std::vector<CScript> scripts;
        FlatSigningProvider out;
        BOOST_REQUIRE(descs[0]->Expand(0, keys, scripts, out));
        FlatSigningProvider tree;
        tree.tr_trees = out.tr_trees;
        const std::string inferred{InferDescriptor(scripts.at(0), tree)->ToString()};
        BOOST_CHECK_EQUAL(inferred.substr(0, inferred.find('#')), nums);
    }

    const ColdStake cs;
    const std::string owner_hex{HexStr(XOnlyPubKey{cs.owner.GetPubKey()})};
    const std::string staker_hex{HexStr(XOnlyPubKey{cs.staker.GetPubKey()})};
    FlatSigningProvider keys;
    std::string error;
    auto descs{Parse(strprintf("tr(%s,stake(%s))", owner_hex, staker_hex), keys, error, /*require_checksum=*/false)};
    BOOST_REQUIRE_MESSAGE(descs.size() == 1, error);
    std::vector<CScript> scripts;
    FlatSigningProvider out;
    BOOST_REQUIRE(descs[0]->Expand(0, keys, scripts, out));
    BOOST_REQUIRE_EQUAL(scripts.size(), 1U);
    BOOST_CHECK(scripts[0] == cs.script);
    const std::string str{descs[0]->ToString()};
    BOOST_CHECK_EQUAL(str.substr(0, str.find('#')), strprintf("tr(%s,stake(%s))", owner_hex, staker_hex));

    // Inferred back from the script and its tree (without the key origins Expand adds).
    FlatSigningProvider tree;
    tree.tr_trees = out.tr_trees;
    const auto inferred{InferDescriptor(cs.script, tree)};
    BOOST_CHECK_EQUAL(inferred->ToString(), str);

    // stake() is a tapscript leaf only.
    BOOST_CHECK(Parse(strprintf("wsh(stake(%s))", HexStr(cs.staker.GetPubKey())), keys, error, false).empty());
    BOOST_CHECK(Parse(strprintf("stake(%s)", HexStr(cs.staker.GetPubKey())), keys, error, false).empty());
}

BOOST_AUTO_TEST_CASE(block_signature)
{
    const ColdStake cs;
    CMutableTransaction coinstake{cs.Spend(/*coinstake=*/true)};
    cs.SignLeaf(coinstake, cs.staker);

    CMutableTransaction coinbase;
    coinbase.vin.resize(1);
    coinbase.vin[0].prevout.SetNull();
    coinbase.vout.emplace_back(0, CScript{} << OP_RETURN);
    CBlock block;
    block.nVersion = VERSIONBITS_TOP_BITS | BLOCK_VERSION_POS_BIT;
    block.vtx = {MakeTransactionRef(coinbase)};
    pos::FinishStakeBlock(block, MakeTransactionRef(coinstake), 1'000'000);
    BOOST_CHECK(GetWitnessCommitmentIndex(block) != NO_WITNESS_COMMITMENT);

    // Signed by the staker key the kernel's leaf reveals.
    BOOST_REQUIRE(pos::SignBlock(block, cs.staker));
    BOOST_CHECK(pos::CheckBlockSignature(block));
    // Not by the owner.
    BOOST_REQUIRE(pos::SignBlock(block, cs.owner));
    BOOST_CHECK(!pos::CheckBlockSignature(block));

    // A key-path kernel spend reveals no staker: no key may sign.
    CMutableTransaction keypath{coinstake};
    keypath.vin[0].scriptWitness.stack = {std::vector<unsigned char>(64, 1)};
    CBlock block2{block};
    block2.vtx[1] = MakeTransactionRef(keypath);
    BOOST_REQUIRE(pos::SignBlock(block2, cs.staker));
    BOOST_CHECK(!pos::CheckBlockSignature(block2));
    // Nor does another tapscript leaf (with the annex too).
    CMutableTransaction other_leaf{coinstake};
    other_leaf.vin[0].scriptWitness.stack[1] = ToByteVector(CScript{} << ToByteVector(XOnlyPubKey{cs.staker.GetPubKey()}) << OP_CHECKSIG);
    block2.vtx[1] = MakeTransactionRef(other_leaf);
    BOOST_REQUIRE(pos::SignBlock(block2, cs.staker));
    BOOST_CHECK(!pos::CheckBlockSignature(block2));
    CMutableTransaction annex{coinstake};
    annex.vin[0].scriptWitness.stack.push_back({ANNEX_TAG, 1});
    block2.vtx[1] = MakeTransactionRef(annex);
    BOOST_REQUIRE(pos::SignBlock(block2, cs.staker));
    BOOST_CHECK(pos::CheckBlockSignature(block2));

    // Reserved (spec 3.10): a leaf of an unknown version has no block signature
    // rule yet, for a soft fork to give it one.
    CMutableTransaction upgrade{coinstake};
    upgrade.vin[0].scriptWitness.stack.back()[0] = 0xc2 | (upgrade.vin[0].scriptWitness.stack.back()[0] & 1);
    const auto signer{pos::GetKernelSigner(upgrade.vin[0])};
    BOOST_REQUIRE(signer);
    BOOST_CHECK(signer->type == pos::KernelSigner::Type::UPGRADE);
    block2.vtx[1] = MakeTransactionRef(upgrade);
    block2.vchBlockSig.clear();
    BOOST_CHECK(pos::CheckBlockSignature(block2));
    block2.vchBlockSig.assign(2420, 7); // e.g. an ML-DSA-44 signature
    BOOST_CHECK(pos::CheckBlockSignature(block2));
}

// A cold-staking coinstake pays its kernel's script back; the kernel must be
// spent through its leaf (or, reserved, a leaf of an unknown version).
BOOST_AUTO_TEST_CASE(coinstake_outputs)
{
    const ColdStake cs;
    const COutPoint kernel{Txid::FromUint256(uint256::ONE), 0};
    const CScript elsewhere{GetScriptForDestination(WitnessV0KeyHash{cs.staker.GetPubKey()})};
    auto check{[&](CMutableTransaction tx) {
        CCoinsViewCache view{&CoinsViewEmpty::Get()};
        view.AddCoin(kernel, Coin{CTxOut{AMOUNT, cs.script}, /*nHeightIn=*/1, /*fCoinBaseIn=*/false}, /*possible_overwrite=*/false);
        TxValidationState state;
        CAmount value_in;
        pos::CheckCoinStake(CTransaction{tx}, state, view, /*nHeight=*/200, value_in);
        return state.IsValid() ? std::string{} : state.GetRejectReason();
    }};
    CMutableTransaction coinstake{cs.Spend(/*coinstake=*/true)};
    cs.SignLeaf(coinstake, cs.staker);
    BOOST_CHECK_EQUAL(check(coinstake), "");
    CMutableTransaction moved{coinstake};
    moved.vout[1].scriptPubKey = elsewhere;
    BOOST_CHECK_EQUAL(check(moved), "bad-cs-output-script");
    CMutableTransaction split{coinstake};
    split.vout[1].nValue -= COIN;
    split.vout.emplace_back(COIN, elsewhere);
    BOOST_CHECK_EQUAL(check(split), "bad-cs-output-script");
    CMutableTransaction keypath{coinstake};
    keypath.vin[0].scriptWitness.stack = {std::vector<unsigned char>(64, 1)};
    BOOST_CHECK_EQUAL(check(keypath), "bad-cs-kernel-signer");
    CMutableTransaction upgrade{moved};
    upgrade.vin[0].scriptWitness.stack.back()[0] = 0xc2 | (upgrade.vin[0].scriptWitness.stack.back()[0] & 1);
    BOOST_CHECK_EQUAL(check(upgrade), "");
}

BOOST_AUTO_TEST_SUITE_END()
