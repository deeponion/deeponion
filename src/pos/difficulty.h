// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_DIFFICULTY_H
#define BITCOIN_POS_DIFFICULTY_H

#include <cstdint>
#include <optional>

class CBlockHeader;
class CBlockIndex;
namespace Consensus {
struct Params;
} // namespace Consensus

/**
 * DeepOnion: separate PoW and PoS difficulty (doc/deeponion-consensus-spec.md,
 * section 3.7).
 */
namespace pos {

/**
 * Whether a PoS block may have new_bits after a PoS block with old_bits (none: the
 * first PoS block), given the per-block retarget's bounds. For headers without a
 * block index (headers presync), like PermittedDifficultyTransition for PoW.
 */
bool PermittedPoSTransition(const Consensus::Params& params, std::optional<uint32_t> old_bits, uint32_t new_bits);

/**
 * Checks the difficulty of a sequence of headers continuing from a block in the
 * index: PoW headers against the last PoW header (PermittedDifficultyTransition),
 * PoS headers against the last PoS header (PermittedPoSTransition).
 */
class DifficultyTransitionChecker
{
public:
    DifficultyTransitionChecker(const Consensus::Params& params, const CBlockIndex& start);
    /** Check the header at height and, if it passes, remember its nBits. */
    bool Check(const CBlockHeader& header, int height);

private:
    const Consensus::Params& m_params;
    uint32_t m_last_pow_bits;
    std::optional<uint32_t> m_last_pos_bits;
};

/** The last block of the given kind at or before pindex (or the genesis block). */
const CBlockIndex* GetLastBlockIndex(const CBlockIndex* pindex, bool proof_of_stake);

/** Target of a PoS block after pindexLast: retargeted every block from the
 *  spacing of the last two PoS blocks (Peercoin's formula). */
unsigned int GetNextPoSTarget(const CBlockIndex* pindexLast, const Consensus::Params& params);

/** Target of a PoW block after pindexLast on a retargeting network: Bitcoin's
 *  retarget every 2016 blocks, taking nBits from PoW blocks only. */
unsigned int GetNextPoWTarget(const CBlockIndex* pindexLast, const Consensus::Params& params);

} // namespace pos

#endif // BITCOIN_POS_DIFFICULTY_H
