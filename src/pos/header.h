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

/** Proof carried by the header itself: proof of work for a PoW header. PoS
 *  headers are not valid until the PoS rules exist (spec section 2.6). */
bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params);

/** CheckHeaderProof, reporting the reason in state. */
bool CheckHeaderProof(const CBlockHeader& header, const Consensus::Params& params, BlockValidationState& state);

/** nVersion as seen by version bits (BIP9): without the PoS bit. */
constexpr int32_t VersionBitsVersion(int32_t version) { return version & ~BLOCK_VERSION_POS_BIT; }

} // namespace pos

#endif // BITCOIN_POS_HEADER_H
