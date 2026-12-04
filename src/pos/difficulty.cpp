// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/difficulty.h>

#include <arith_uint256.h>
#include <chain.h>
#include <consensus/params.h>
#include <pow.h>
#include <primitives/block.h>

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

bool PermittedPoSTransition(const Consensus::Params& params, std::optional<uint32_t> old_bits, uint32_t new_bits)
{
    const arith_uint256 limit{UintToArith256(params.pos.pos_limit)};
    bool negative, overflow;
    arith_uint256 target;
    target.SetCompact(new_bits, &negative, &overflow);
    if (negative || overflow || target == 0 || target > limit) return false;
    if (params.pos.pos_no_retargeting || !old_bits) return new_bits == limit.GetCompact();

    // GetNextPoSTarget: old * ((N - 1) * T + 2 * actual) / ((N + 1) * T) with
    // 0 <= actual <= N * T, so between old * (N - 1) / (N + 1) and old * (3N - 1) / (N + 1),
    // rounded down by GetCompact.
    arith_uint256 old;
    old.SetCompact(*old_bits);
    if (old > limit) old = limit;
    const uint64_t n{static_cast<uint64_t>(params.pos.pos_retarget_window)};
    arith_uint256 lowest{old};
    lowest *= n - 1;
    lowest /= n + 1;
    arith_uint256 highest{old};
    highest *= 3 * n - 1;
    highest /= n + 1;
    if (highest > limit) highest = limit;
    arith_uint256 lowest_compact;
    lowest_compact.SetCompact(lowest.GetCompact());
    return target >= lowest_compact && target <= highest;
}

DifficultyTransitionChecker::DifficultyTransitionChecker(const Consensus::Params& params, const CBlockIndex& start)
    : m_params{params},
      m_last_pow_bits{GetLastBlockIndex(&start, /*proof_of_stake=*/false)->nBits}
{
    const CBlockIndex* last_pos{GetLastBlockIndex(&start, /*proof_of_stake=*/true)};
    if (last_pos->IsProofOfStake()) m_last_pos_bits = last_pos->nBits;
}

bool DifficultyTransitionChecker::Check(const CBlockHeader& header, int height)
{
    if (header.IsProofOfStake()) {
        if (!PermittedPoSTransition(m_params, m_last_pos_bits, header.nBits)) return false;
        m_last_pos_bits = header.nBits;
    } else {
        if (!PermittedDifficultyTransition(m_params, height, m_last_pow_bits, header.nBits)) return false;
        m_last_pow_bits = header.nBits;
    }
    return true;
}

} // namespace pos
