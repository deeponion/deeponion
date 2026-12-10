// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_COLDSTAKE_H
#define BITCOIN_POS_COLDSTAKE_H

#include <pubkey.h>
#include <script/script.h>

#include <optional>
#include <span>

/**
 * DeepOnion: cold staking (doc/deeponion-consensus-spec.md, section 3.8).
 *
 * A cold-staking output is a P2TR output whose script tree has a leaf
 *
 *     OP_COINSTAKEVERIFY <staker x-only key> OP_CHECKSIG
 *
 * The leaf is only valid in a coinstake, and a cold-staking coinstake pays its
 * kernel's script back, so the staker can stake the coins but not move them.
 * The wallet makes tr(NUMS_H,{pk(OWNER),stake(STAKER)}): the owner spends
 * through their own leaf, and the coins do not depend on the key path, which
 * a soft fork may disable against quantum attacks (spec 3.10).
 */
namespace pos {

/** Size of the cold-staking leaf script. */
static constexpr size_t COLD_STAKE_LEAF_SIZE{1 + 1 + 32 + 1};

/** The cold-staking leaf for a staker key. */
inline CScript GetColdStakeLeaf(const XOnlyPubKey& staker)
{
    return CScript() << OP_COINSTAKEVERIFY << ToByteVector(staker) << OP_CHECKSIG;
}

/** The staker key of a cold-staking leaf script, if script is one. */
inline std::optional<XOnlyPubKey> MatchColdStakeLeaf(std::span<const unsigned char> script)
{
    if (script.size() != COLD_STAKE_LEAF_SIZE || script[0] != OP_COINSTAKEVERIFY || script[1] != 32 ||
        script[COLD_STAKE_LEAF_SIZE - 1] != OP_CHECKSIG) {
        return std::nullopt;
    }
    return XOnlyPubKey{script.subspan(2, 32)};
}

} // namespace pos

#endif // BITCOIN_POS_COLDSTAKE_H
