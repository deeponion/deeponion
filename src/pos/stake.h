// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_STAKE_H
#define BITCOIN_POS_STAKE_H

#include <consensus/amount.h>

class BlockValidationState;
class CBlock;
class CBlockIndex;
class CCoinsViewCache;
class CScript;
class CTransaction;
class TxValidationState;
namespace Consensus {
struct Params;
} // namespace Consensus

/** DeepOnion: proof-of-stake block rules (doc/deeponion-consensus-spec.md, sections 3.3 to 3.6). */
namespace pos {

/** Context-free rules: coinstake position, zero-value coinbase in PoS blocks
 *  and (if check_signature) the block signature. */
bool CheckBlock(const CBlock& block, BlockValidationState& state, bool check_signature);

/** Block signature: a 65-byte compact signature of the block hash by the key
 *  the coinstake's first output pays to (P2PK, P2PKH or P2WPKH), or for a
 *  P2TR output (cold staking) by the staker key of the cold-staking leaf the
 *  kernel input spends through. */
bool CheckBlockSignature(const CBlock& block);

/** Whether script is one a PoS block can be signed for. */
bool IsStakeScript(const CScript& script);

/** Kernel rules against the UTXO set before the block: the kernel input
 *  exists, is deep and large enough, and its kernel hash meets the target. */
bool CheckProofOfStake(const CBlock& block, const CBlockIndex* pindexPrev, const CCoinsViewCache& view,
                       const Consensus::Params& params, BlockValidationState& state);

/** Coinstake inputs and outputs at nHeight (in place of Consensus::CheckTxInputs,
 *  as the coinstake's outputs exceed its inputs): every input is available and
 *  mature and spends the kernel's script, and every output after the empty
 *  marker pays that script. value_in is set to the total input value. */
bool CheckCoinStake(const CTransaction& tx, TxValidationState& state, const CCoinsViewCache& view, int nHeight, CAmount& value_in);

} // namespace pos

#endif // BITCOIN_POS_STAKE_H
