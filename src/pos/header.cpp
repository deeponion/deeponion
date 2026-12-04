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
    if (header.IsProofOfStake()) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-pos-not-enabled", "proof-of-stake blocks are not valid yet");
    }
    if (!CheckProofOfWork(GetPoWHash(header), header.nBits, params)) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "high-hash", "proof of work failed");
    }
    return true;
}

} // namespace pos
