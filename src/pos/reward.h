// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_REWARD_H
#define BITCOIN_POS_REWARD_H

#include <consensus/amount.h>

namespace Consensus {
struct Params;
} // namespace Consensus

/** DeepOnion: block rewards (doc/deeponion-consensus-spec.md, section 3.6). */
namespace pos {

/** Reward of a proof-of-work block at nHeight: the PoW base reward, halved every
 *  nSubsidyHalvingInterval blocks, and 0 after the PoW phase. */
CAmount GetPoWReward(int nHeight, const Consensus::Params& params);

/** Reward of a proof-of-stake block at nHeight: R0 during the overlap, then
 *  halved every pos_halving_interval blocks counted from pow_last_height + 1. */
CAmount GetPoSReward(int nHeight, const Consensus::Params& params);

} // namespace pos

#endif // BITCOIN_POS_REWARD_H
