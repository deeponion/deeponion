// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/kernel.h>

#include <arith_uint256.h>
#include <chain.h>
#include <consensus/params.h>
#include <hash.h>
#include <primitives/block.h>
#include <primitives/transaction.h>

namespace pos {

uint256 ComputeStakeModifier(const uint256& prev_modifier, const CBlock& block)
{
    const uint256 entropy{block.IsProofOfStake() && block.vtx.size() >= 2 && !block.vtx[1]->vin.empty() ?
                              block.vtx[1]->vin[0].prevout.hash.ToUint256() :
                              block.GetHash()};
    return (HashWriter{} << prev_modifier << entropy).GetHash();
}

uint256 ComputeKernelHash(const uint256& modifier, const COutPoint& prevout, uint32_t time)
{
    return (HashWriter{} << modifier << prevout.hash << prevout.n << time).GetHash();
}

bool CheckKernelTarget(const uint256& kernel, CAmount amount, uint32_t nBits, const Consensus::Params& params)
{
    if (amount <= 0) return false;
    bool negative, overflow;
    arith_uint256 target;
    target.SetCompact(nBits, &negative, &overflow);
    if (negative || overflow || target == 0 || target > UintToArith256(params.pos.pos_limit)) return false;
    return UintToArith256(kernel) / arith_uint256{static_cast<uint64_t>(amount)} <= target;
}

bool HasStakeModifier(const CBlockIndex& index)
{
    // The genesis modifier is 0 by definition; a computed one is a hash, never 0 in practice.
    return index.nHeight == 0 || !index.nStakeModifier.IsNull();
}

} // namespace pos
