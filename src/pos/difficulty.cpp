// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/difficulty.h>

#include <arith_uint256.h>
#include <chain.h>
#include <consensus/params.h>

#include <cassert>

namespace pos {

const CBlockIndex* GetLastBlockIndex(const CBlockIndex* pindex, bool proof_of_stake)
{
    while (pindex && pindex->pprev && pindex->IsProofOfStake() != proof_of_stake) {
        pindex = pindex->pprev;
    }
    return pindex;
}

unsigned int GetNextPoSTarget(const CBlockIndex* pindexLast, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);
    const arith_uint256 limit{UintToArith256(params.pos.pos_limit)};
    if (params.pos.pos_no_retargeting) return limit.GetCompact();

    // The first two PoS blocks use the limit.
    const CBlockIndex* prev{GetLastBlockIndex(pindexLast, /*proof_of_stake=*/true)};
    if (!prev->IsProofOfStake() || !prev->pprev) return limit.GetCompact();
    const CBlockIndex* prev_prev{GetLastBlockIndex(prev->pprev, /*proof_of_stake=*/true)};
    if (!prev_prev->IsProofOfStake()) return limit.GetCompact();

    const int64_t spacing{params.pos.pos_target_spacing.count()};
    const int64_t window{params.pos.pos_retarget_window};
    int64_t actual{prev->GetBlockTime() - prev_prev->GetBlockTime()};
    if (actual < 0) actual = spacing;
    // Bound one step so the multiplication below cannot overflow.
    if (actual > window * spacing) actual = window * spacing;

    // target = prev_target * ((N - 1) * T + 2 * actual) / ((N + 1) * T)
    arith_uint256 target;
    target.SetCompact(prev->nBits);
    const uint64_t numerator{static_cast<uint64_t>((window - 1) * spacing + 2 * actual)};
    const uint64_t denominator{static_cast<uint64_t>((window + 1) * spacing)};
    if (target > limit) target = limit;
    target *= numerator;
    target /= denominator;
    if (target == 0 || target > limit) target = limit;
    return target.GetCompact();
}

unsigned int GetNextPoWTarget(const CBlockIndex* pindexLast, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);
    const CBlockIndex* last_pow{GetLastBlockIndex(pindexLast, /*proof_of_stake=*/false)};
    const int64_t interval{params.DifficultyAdjustmentInterval()};
    if ((pindexLast->nHeight + 1) % interval != 0) return last_pow->nBits;

    const CBlockIndex* first{pindexLast->GetAncestor(pindexLast->nHeight - (interval - 1))};
    assert(first);
    int64_t timespan{pindexLast->GetBlockTime() - first->GetBlockTime()};
    if (timespan < params.nPowTargetTimespan / 4) timespan = params.nPowTargetTimespan / 4;
    if (timespan > params.nPowTargetTimespan * 4) timespan = params.nPowTargetTimespan * 4;

    // As Bitcoin (BIP94: the first block of the period), but from PoW blocks.
    const CBlockIndex* bits_from{params.enforce_BIP94 ? GetLastBlockIndex(first, /*proof_of_stake=*/false) : last_pow};
    const arith_uint256 limit{UintToArith256(params.powLimit)};
    arith_uint256 target;
    target.SetCompact(bits_from->nBits);
    target *= timespan;
    target /= params.nPowTargetTimespan;
    if (target > limit) target = limit;
    return target.GetCompact();
}

} // namespace pos
