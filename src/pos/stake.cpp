// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/stake.h>

#include <chain.h>
#include <coins.h>
#include <consensus/consensus.h>
#include <consensus/params.h>
#include <consensus/validation.h>
#include <pos/coldstake.h>
#include <pos/kernel.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/solver.h>
#include <tinyformat.h>

#include <vector>

namespace pos {

bool CheckBlock(const CBlock& block, BlockValidationState& state, bool check_signature)
{
    // A coinstake may only be the second transaction of a PoS block.
    for (size_t i = 1; i < block.vtx.size(); ++i) {
        if (block.vtx[i]->IsCoinStake() && !(i == 1 && block.IsProofOfStake())) {
            return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-position", "coinstake outside the second transaction of a PoS block");
        }
    }
    if (!block.IsProofOfStake()) return true;

    if (block.vtx.size() < 2 || !block.vtx[1]->IsCoinStake()) {
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-missing", "PoS block without a coinstake");
    }
    for (const CTxOut& out : block.vtx[0]->vout) {
        if (out.nValue != 0) {
            return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cb-pos-value", "PoS block coinbase pays a value");
        }
    }
    if (check_signature && !CheckBlockSignature(block)) {
        // The block hash does not commit to the signature, so a bad one says
        // nothing about the block itself: like a malleated witness, it must not
        // mark the hash invalid (BLOCK_MUTATED), or anyone could relay a valid
        // block with a broken signature to have it rejected for good.
        return state.Invalid(BlockValidationResult::BLOCK_MUTATED, "bad-blk-signature", "invalid PoS block signature");
    }
    return true;
}

bool IsStakeScript(const CScript& script)
{
    std::vector<std::vector<unsigned char>> solutions;
    const TxoutType type{Solver(script, solutions)};
    return type == TxoutType::PUBKEY || type == TxoutType::PUBKEYHASH || type == TxoutType::WITNESS_V0_KEYHASH ||
           type == TxoutType::WITNESS_V1_TAPROOT;
}

bool CheckBlockSignature(const CBlock& block)
{
    if (!block.IsProofOfStake() || block.vtx.size() < 2 || block.vtx[1]->vout.size() < 2) return false;
    if (block.vchBlockSig.size() != CPubKey::COMPACT_SIGNATURE_SIZE) return false;

    CPubKey signer;
    if (!signer.RecoverCompact(block.GetHash(), block.vchBlockSig)) return false;

    std::vector<std::vector<unsigned char>> solutions;
    switch (Solver(block.vtx[1]->vout[1].scriptPubKey, solutions)) {
    case TxoutType::PUBKEY:
        return signer == CPubKey{solutions[0]};
    case TxoutType::PUBKEYHASH:
    case TxoutType::WITNESS_V0_KEYHASH:
        return signer.GetID() == CKeyID{uint160{solutions[0]}};
    case TxoutType::WITNESS_V1_TAPROOT: {
        // Cold staking: the kernel input spends through a cold-staking leaf,
        // and the staker key in that leaf signs. The coinstake rules check
        // that the kernel's script is this output's script, and script
        // validation that the leaf belongs to it.
        const auto staker{GetColdStakeKey(block.vtx[1]->vin[0].scriptWitness.stack)};
        return staker && XOnlyPubKey{signer} == *staker;
    }
    default:
        return false;
    }
}

bool CheckProofOfStake(const CBlock& block, const CBlockIndex* pindexPrev, const CCoinsViewCache& view,
                       const Consensus::Params& params, BlockValidationState& state)
{
    if (!block.IsProofOfStake()) return true;
    const COutPoint& prevout{block.vtx[1]->vin[0].prevout};
    const Coin& coin{view.AccessCoin(prevout)};
    if (coin.IsSpent()) {
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-kernel-missing", "kernel input missing or spent");
    }
    if (coin.out.nValue < params.pos.min_stake_amount) {
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-kernel-amount", "kernel input below the minimum stake amount");
    }
    const int height{pindexPrev->nHeight + 1};
    if (height - static_cast<int>(coin.nHeight) < params.pos.stake_min_depth) {
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-kernel-depth",
                             strprintf("kernel input at depth %d, need %d", height - coin.nHeight, params.pos.stake_min_depth));
    }
    const uint256 kernel{ComputeKernelHash(pindexPrev->nStakeModifier, prevout, block.nTime)};
    if (!CheckKernelTarget(kernel, coin.out.nValue, block.nBits, params)) {
        return state.Invalid(BlockValidationResult::BLOCK_CONSENSUS, "bad-cs-kernel", "kernel hash does not meet the target");
    }
    return true;
}

bool CheckCoinStake(const CTransaction& tx, TxValidationState& state, const CCoinsViewCache& view, int nHeight, CAmount& value_in)
{
    value_in = 0;
    const Coin& kernel{view.AccessCoin(tx.vin[0].prevout)};
    if (kernel.IsSpent()) {
        return state.Invalid(TxValidationResult::TX_MISSING_INPUTS, "bad-txns-inputs-missingorspent", "coinstake kernel input missing or spent");
    }
    const CScript script{kernel.out.scriptPubKey};
    for (const CTxIn& in : tx.vin) {
        const Coin& coin{view.AccessCoin(in.prevout)};
        if (coin.IsSpent()) {
            return state.Invalid(TxValidationResult::TX_MISSING_INPUTS, "bad-txns-inputs-missingorspent", "coinstake input missing or spent");
        }
        if (coin.IsCoinBase() && nHeight - coin.nHeight < COINBASE_MATURITY) {
            return state.Invalid(TxValidationResult::TX_PREMATURE_SPEND, "bad-txns-premature-spend-of-coinbase",
                                 strprintf("tried to spend coinbase or coinstake at depth %d", nHeight - coin.nHeight));
        }
        if (coin.out.scriptPubKey != script) {
            return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-input-script", "coinstake input not from the kernel's script");
        }
        value_in += coin.out.nValue;
        if (!MoneyRange(coin.out.nValue) || !MoneyRange(value_in)) {
            return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-txns-inputvalues-outofrange");
        }
    }
    for (size_t i = 1; i < tx.vout.size(); ++i) {
        if (tx.vout[i].scriptPubKey != script) {
            return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-output-script", "coinstake output does not pay the kernel's script");
        }
    }
    if (!IsStakeScript(script)) {
        return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-script-type", "kernel script cannot sign a block");
    }
    return true;
}

} // namespace pos
