// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/header.h>

#include <consensus/params.h>
#include <consensus/validation.h>
#include <pow.h>
#include <uint256.h>

namespace pos {

uint256 GetPoWHash(const CBlockHeader& header)
{
    // SHA256d for now (porting plan, decision 3): the same as the block ID.
    return header.GetHash();
}

bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params)
{
    BlockValidationState state;
    return CheckHeaderProof(header, params, state);
}

bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params, BlockValidationState& state)
{
    if (header.IsProofOfStake()) return true;
    if (!CheckProofOfWork(GetPoWHash(header), header.nBits, params)) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "high-hash", "proof of work failed");
    }
    return true;
}

bool ContextualCheckHeader(const CBlockHeader& header, int height, int fork_depth, const Consensus::Params& params, BlockValidationState& state)
{
    if (!header.IsProofOfStake() && height > params.pos.pow_last_height) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-pow-height", "proof-of-work block after the PoW phase");
    }
    if (header.IsProofOfStake() && header.nTime % params.pos.stake_timestamp_granularity.count() != 0) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-pos-time-mask", "PoS block timestamp not on the stake granularity");
    }
    if (params.pos.max_reorg_depth > 0 && fork_depth > params.pos.max_reorg_depth) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-fork-too-deep", "fork deeper than the maximum reorg depth");
    }
    return true;
}

} // namespace pos
