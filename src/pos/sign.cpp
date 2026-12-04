// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/sign.h>

#include <key.h>
#include <primitives/block.h>

namespace pos {

bool SignBlock(CBlock& block, const CKey& key)
{
    if (!block.IsProofOfStake()) return false;
    return key.SignCompact(block.GetHash(), block.vchBlockSig);
}

} // namespace pos
