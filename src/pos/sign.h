// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_SIGN_H
#define BITCOIN_POS_SIGN_H

#include <primitives/transaction.h>

#include <cstdint>

class CBlock;
class CKey;

namespace pos {

/** DeepOnion: sign a PoS block (vchBlockSig) with the staking key. */
bool SignBlock(CBlock& block, const CKey& key);

/** DeepOnion: complete a PoS block template (a block whose coinbase pays
 *  nothing): insert the coinstake as its second transaction, set its time and
 *  recompute the witness commitment and the merkle root. Sign it afterwards. */
void FinishStakeBlock(CBlock& block, CTransactionRef coinstake, uint32_t time);

} // namespace pos

#endif // BITCOIN_POS_SIGN_H
