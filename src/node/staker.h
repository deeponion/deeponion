// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_NODE_STAKER_H
#define BITCOIN_NODE_STAKER_H

#include <consensus/amount.h>
#include <primitives/block.h>
#include <uint256.h>

#include <cstdint>
#include <optional>

/** DeepOnion: the node's side of staking. The wallet looks for kernels and
 *  builds coinstakes (src/wallet/stake.cpp); the node gives it the chain state
 *  it needs and assembles the block around the coinstake. */
namespace node {
struct NodeContext;

/** What a staker needs to look for a kernel on the active tip. */
struct StakeContext {
    uint256 prev_hash;
    //! Height of the block to stake.
    int height{0};
    //! Stake modifier after the tip.
    uint256 modifier;
    //! PoS target (nBits) of the block to stake.
    uint32_t nbits{0};
    int64_t median_time_past{0};
};

/** A PoS block template on the tip: mempool transactions and a coinbase that
 *  pays nothing, without the coinstake (pos::FinishStakeBlock adds it). */
struct StakeBlockTemplate {
    CBlock block;
    //! Fees of the block's transactions, which the coinstake may claim.
    CAmount fees{0};
};

/** Weight reserved for the coinstake in a PoS block template, on top of the
 *  coinbase's: room for about 100 inputs. */
static constexpr uint64_t STAKE_RESERVED_WEIGHT{40'000};

std::optional<StakeContext> GetStakeContext(NodeContext& node);

/** A template on prev_hash, or nothing if the tip has moved on. */
std::optional<StakeBlockTemplate> CreateStakeBlockTemplate(NodeContext& node, const uint256& prev_hash);
} // namespace node

#endif // BITCOIN_NODE_STAKER_H
