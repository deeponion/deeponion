// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_DIFFICULTY_H
#define BITCOIN_POS_DIFFICULTY_H

class CBlockIndex;
namespace Consensus {
struct Params;
} // namespace Consensus

/**
 * DeepOnion: separate PoW and PoS difficulty (doc/deeponion-consensus-spec.md,
 * section 3.7).
 */
namespace pos {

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
