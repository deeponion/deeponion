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
#include <script/interpreter.h>
#include <script/script.h>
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
    // DeepOnion: no P2PK, whose output shows its public key (spec 3.10).
    std::vector<std::vector<unsigned char>> solutions;
    const TxoutType type{Solver(script, solutions)};
    return type == TxoutType::PUBKEYHASH || type == TxoutType::WITNESS_V0_KEYHASH || type == TxoutType::WITNESS_V1_TAPROOT;
}

std::optional<KernelSigner> GetKernelSigner(const CTxIn& in)
{
    const auto& stack{in.scriptWitness.stack};
    if (!in.scriptSig.empty()) {
        // P2PKH: two pushes, the second the public key.
        if (!stack.empty()) return std::nullopt;
        std::vector<std::vector<unsigned char>> pushes;
        CScript::const_iterator pc{in.scriptSig.begin()};
        while (pc < in.scriptSig.end()) {
            opcodetype opcode;
            std::vector<unsigned char> data;
            if (!in.scriptSig.GetOp(pc, opcode, data) || opcode > OP_PUSHDATA4) return std::nullopt;
            pushes.push_back(std::move(data));
        }
        const CPubKey pubkey{pushes.size() == 2 ? pushes[1] : std::vector<unsigned char>{}};
        if (!pubkey.IsValid()) return std::nullopt;
        return KernelSigner{.type = KernelSigner::Type::PKH, .pubkey = pubkey, .xonly = {}};
    }
    if (stack.size() == 2) {
        // P2WPKH. (A two-item taproot script path spend whose control block
        // reads as a public key, of leaf version 0x02, 0x04 or 0x06, lands here,
        // and CheckCoinStake rejects it.)
        const CPubKey pubkey{stack[1]};
        if (pubkey.IsValid()) return KernelSigner{.type = KernelSigner::Type::WPKH, .pubkey = pubkey, .xonly = {}};
    }
    // P2TR through a script path (BIP341), the last item after the annex
    // being the control block.
    size_t size{stack.size()};
    if (size >= 2 && !stack[size - 1].empty() && stack[size - 1][0] == ANNEX_TAG) --size;
    if (size < 2) return std::nullopt;
    const auto& control{stack[size - 1]};
    if (control.size() < TAPROOT_CONTROL_BASE_SIZE || control.size() > TAPROOT_CONTROL_MAX_SIZE ||
        (control.size() - TAPROOT_CONTROL_BASE_SIZE) % TAPROOT_CONTROL_NODE_SIZE != 0) {
        return std::nullopt;
    }
    if ((control[0] & TAPROOT_LEAF_MASK) != TAPROOT_LEAF_TAPSCRIPT) {
        return KernelSigner{.type = KernelSigner::Type::UPGRADE, .pubkey = {}, .xonly = {}};
    }
    const auto staker{MatchColdStakeLeaf(stack[size - 2])};
    if (!staker) return std::nullopt;
    return KernelSigner{.type = KernelSigner::Type::COLD, .pubkey = {}, .xonly = *staker};
}

bool CheckBlockSignature(const CBlock& block)
{
    if (!block.IsProofOfStake() || block.vtx.size() < 2 || block.vtx[1]->vin.empty()) return false;
    const auto signer{GetKernelSigner(block.vtx[1]->vin[0])};
    if (!signer) return false;
    // Reserved for a soft fork that gives such leaves a block signature (spec 3.10).
    if (signer->type == KernelSigner::Type::UPGRADE) return true;

    if (block.vchBlockSig.size() != CPubKey::COMPACT_SIGNATURE_SIZE) return false;
    CPubKey recovered;
    if (!recovered.RecoverCompact(block.GetHash(), block.vchBlockSig)) return false;
    switch (signer->type) {
    case KernelSigner::Type::PKH:
    case KernelSigner::Type::WPKH:
        return recovered == signer->pubkey;
    case KernelSigner::Type::COLD:
        return XOnlyPubKey{recovered} == signer->xonly;
    case KernelSigner::Type::UPGRADE:
        break;
    }
    return false;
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
    if (!IsStakeScript(script)) {
        return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-script-type", "kernel script cannot sign a block");
    }
    // The signer the block signature was checked against belongs to the kernel's script.
    const auto signer{GetKernelSigner(tx.vin[0])};
    std::vector<std::vector<unsigned char>> solutions;
    const TxoutType type{Solver(script, solutions)};
    bool signer_ok{false};
    if (signer) {
        switch (type) {
        case TxoutType::PUBKEYHASH:
            signer_ok = signer->type == KernelSigner::Type::PKH && signer->pubkey.GetID() == CKeyID{uint160{solutions[0]}};
            break;
        case TxoutType::WITNESS_V0_KEYHASH:
            signer_ok = signer->type == KernelSigner::Type::WPKH && signer->pubkey.GetID() == CKeyID{uint160{solutions[0]}};
            break;
        case TxoutType::WITNESS_V1_TAPROOT:
            // Script validation checks that the leaf is in the output's tree.
            signer_ok = signer->type == KernelSigner::Type::COLD || signer->type == KernelSigner::Type::UPGRADE;
            break;
        default:
            break;
        }
    }
    if (!signer_ok) {
        return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-kernel-signer", "kernel input does not reveal its script's key");
    }
    // Cold staking: the staker may stake the coins but not move them. Other
    // stakes may pay anywhere, such as a fresh address (spec 3.10).
    if (signer->type == KernelSigner::Type::COLD) {
        for (size_t i = 1; i < tx.vout.size(); ++i) {
            if (tx.vout[i].scriptPubKey != script) {
                return state.Invalid(TxValidationResult::TX_CONSENSUS, "bad-cs-output-script", "cold-staking coinstake output does not pay the kernel's script");
            }
        }
    }
    return true;
}

} // namespace pos
