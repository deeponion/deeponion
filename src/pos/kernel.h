// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_KERNEL_H
#define BITCOIN_POS_KERNEL_H

#include <consensus/amount.h>
#include <uint256.h>

#include <cstdint>

class CBlock;
class CBlockIndex;
class COutPoint;
namespace Consensus {
struct Params;
} // namespace Consensus

/** DeepOnion: stake modifier and kernel (doc/deeponion-consensus-spec.md, sections 3.2 and 3.3). */
namespace pos {

/** Stake modifier after block: H(prev_modifier || x), x = the kernel prevout's
 *  txid for a PoS block, the block hash for a PoW block. */
uint256 ComputeStakeModifier(const uint256& prev_modifier, const CBlock& block);

/** Kernel hash: H(modifier || prevout.hash || prevout.n || time). */
uint256 ComputeKernelHash(const uint256& modifier, const COutPoint& prevout, uint32_t time);

/** Whether the kernel meets the target: kernel / amount <= target(nBits). */
bool CheckKernelTarget(const uint256& kernel, CAmount amount, uint32_t nBits, const Consensus::Params& params);

/** Whether the stake modifier after this block is known (set when the block was stored or connected). */
bool HasStakeModifier(const CBlockIndex& index);

} // namespace pos

#endif // BITCOIN_POS_KERNEL_H
