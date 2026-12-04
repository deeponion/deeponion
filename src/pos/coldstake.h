// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_COLDSTAKE_H
#define BITCOIN_POS_COLDSTAKE_H

#include <pubkey.h>
#include <script/interpreter.h>
#include <script/script.h>

#include <optional>
#include <span>
#include <vector>

/**
 * DeepOnion: cold staking (doc/deeponion-consensus-spec.md, section 3.8).
 *
 * A cold-staking output is a P2TR output whose internal key belongs to the
 * owner and whose script tree has a leaf
 *
 *     OP_COINSTAKEVERIFY <staker x-only key> OP_CHECKSIG
 *
 * (descriptor: tr(OWNER,stake(STAKER))). The leaf is only valid in a coinstake,
 * and a coinstake pays its kernel's script back, so the staker can stake the
 * coins but not move them; the owner spends them through the key path.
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

/** The staker key revealed by a taproot input witness, if the input spends
 *  through a cold-staking leaf (a tapscript leaf, as BIP341 encodes it). */
inline std::optional<XOnlyPubKey> GetColdStakeKey(const std::vector<std::vector<unsigned char>>& stack)
{
    size_t size{stack.size()};
    if (size >= 2 && !stack[size - 1].empty() && stack[size - 1][0] == ANNEX_TAG) --size;
    if (size < 2) return std::nullopt;
    const auto& control{stack[size - 1]};
    if (control.size() < TAPROOT_CONTROL_BASE_SIZE || control.size() > TAPROOT_CONTROL_MAX_SIZE ||
        (control.size() - TAPROOT_CONTROL_BASE_SIZE) % TAPROOT_CONTROL_NODE_SIZE != 0 ||
        (control[0] & TAPROOT_LEAF_MASK) != TAPROOT_LEAF_TAPSCRIPT) {
        return std::nullopt;
    }
    return MatchColdStakeLeaf(stack[size - 2]);
}

} // namespace pos

#endif // BITCOIN_POS_COLDSTAKE_H
