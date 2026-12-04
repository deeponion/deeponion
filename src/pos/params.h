// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_PARAMS_H
#define BITCOIN_POS_PARAMS_H

#include <consensus/amount.h>
#include <uint256.h>

#include <chrono>
#include <cstdint>

namespace Consensus {

/**
 * DeepOnion: proof-of-stake consensus parameters, held in Consensus::Params::pos.
 *
 * Values are set per network in src/kernel/chainparams.cpp. See
 * doc/deeponion-porting-plan.md (section 4, items 8-11 and 14) for the design.
 * The rules that use them are in src/pos/ and doc/deeponion-consensus-spec.md.
 */
struct PoSParams {
    /** Hard cap on total supply; the reward schedule never exceeds it. */
    static constexpr CAmount MAX_SUPPLY{MAX_MONEY};

    /** Last height at which a proof-of-work block is valid (launch phase). */
    int pow_last_height{0};
    /** Coins minted by the whole proof-of-work launch phase (before rounding). */
    CAmount pow_phase_supply{0};
    /** Proof-of-stake reward halving interval, counted from pow_last_height + 1. */
    int pos_halving_interval{1};
    /** Base proof-of-stake reward R0 (before halvings). */
    CAmount pos_base_reward{0};
    /** Easiest proof-of-stake target. */
    uint256 pos_limit{};
    /** Proof-of-stake retargeting averages over this many target spacings. */
    int pos_retarget_window{1};
    /** Target spacing of proof-of-stake blocks. */
    std::chrono::seconds pos_target_spacing{60};
    /** Minimum depth (in blocks) of the kernel input of a coinstake. */
    int stake_min_depth{0};
    /** Minimum value of the kernel input of a coinstake. */
    CAmount min_stake_amount{0};
    /** Coinbase and coinstake outputs are spendable after this many blocks
     *  (consensus uses COINBASE_MATURITY, which this must equal). */
    int maturity{0};
    /** Nodes refuse to reorganize deeper than this many blocks (0: no limit). */
    int max_reorg_depth{0};
    /** Blocks may be at most this far ahead of the local clock. */
    std::chrono::seconds max_future_block_time{0};
    /** PoS block timestamps must be a multiple of this many seconds. */
    std::chrono::seconds stake_timestamp_granularity{1};
    /** Keep the PoS target at its limit (regtest only). */
    bool pos_no_retargeting{false};

    /** Base reward of each proof-of-work block: pow_phase_supply spread evenly, rounded down. */
    constexpr CAmount PowReward() const
    {
        return pow_last_height > 0 ? pow_phase_supply / pow_last_height : 0;
    }

    /** Coins actually minted by the proof-of-work phase. */
    constexpr CAmount PowPhaseTotal() const
    {
        return PowReward() * pow_last_height;
    }

    /**
     * Base proof-of-stake reward R0 for a supply cap: chosen so that the
     * halving series R0 * H * (1 + 1/2 + 1/4 + ...) fills MAX_SUPPLY - PowPhaseTotal().
     */
    constexpr CAmount CappedPosBaseReward() const
    {
        return (MAX_SUPPLY - PowPhaseTotal()) / (2 * CAmount{pos_halving_interval});
    }

    /** Base proof-of-stake reward R0. */
    constexpr CAmount PosBaseReward() const { return pos_base_reward; }
};

} // namespace Consensus

#endif // BITCOIN_POS_PARAMS_H
