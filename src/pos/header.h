// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_HEADER_H
#define BITCOIN_POS_HEADER_H

#include <primitives/block.h>

#include <cstdint>

class BlockValidationState;
class uint256;
namespace Consensus {
struct Params;
} // namespace Consensus

/**
 * DeepOnion: block header rules for PoW and PoS headers.
 * See doc/deeponion-consensus-spec.md, section 2.
 */
namespace pos {

/** Hash a PoW header's proof of work is checked against. Separate from the
 *  block ID so the PoW algorithm can change without changing block IDs. */
uint256 GetPoWHash(const CBlockHeader& header);

/** Proof carried by the header itself: proof of work for a PoW header. A PoS
 *  header carries none; its kernel and signature are checked with the block. */
bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params);

/** CheckHeaderProof, reporting the reason in state. */
bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params, BlockValidationState& state);

/**
 * Header rules that need the previous block (spec sections 3.1, 3.3 and 3.9):
 * - PoW headers only up to pow_last_height;
 * - PoS timestamps a multiple of stake_timestamp_granularity;
 * - no fork more than max_reorg_depth blocks below the active tip.
 * fork_depth is the active tip's height minus the height of the last block the
 * header's chain shares with the active chain.
 */
bool ContextualCheckHeader(const CBlockHeader& header, int height, int fork_depth, const Consensus::Params& params, BlockValidationState& state);

/** nVersion as seen by version bits (BIP9): without the PoS bit. */
constexpr int32_t VersionBitsVersion(int32_t version) { return version & ~BLOCK_VERSION_POS_BIT; }

} // namespace pos

#endif // BITCOIN_POS_HEADER_H
