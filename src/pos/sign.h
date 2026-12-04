// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_SIGN_H
#define BITCOIN_POS_SIGN_H

class CBlock;
class CKey;

namespace pos {

/** DeepOnion: sign a PoS block (vchBlockSig) with the staking key. */
bool SignBlock(CBlock& block, const CKey& key);

} // namespace pos

#endif // BITCOIN_POS_SIGN_H
