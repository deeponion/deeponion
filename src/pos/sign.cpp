// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/sign.h>

#include <consensus/merkle.h>
#include <consensus/validation.h>
#include <hash.h>
#include <key.h>
#include <primitives/block.h>
#include <script/script.h>

#include <algorithm>
#include <vector>

namespace pos {

bool SignBlock(CBlock& block, const CKey& key)
{
    if (!block.IsProofOfStake()) return false;
    return key.SignCompact(block.GetHash(), block.vchBlockSig);
}

void FinishStakeBlock(CBlock& block, CTransactionRef coinstake, uint32_t time)
{
    block.vtx.insert(block.vtx.begin() + 1, std::move(coinstake));
    block.nTime = time;

    // The witness commitment (BIP141), as the node's block assembler makes it.
    CMutableTransaction coinbase{*block.vtx[0]};
    if (coinbase.vin[0].scriptWitness.stack.empty()) {
        coinbase.vin[0].scriptWitness.stack.assign(1, std::vector<unsigned char>(32, 0));
    }
    int index{GetWitnessCommitmentIndex(block)};
    if (index == NO_WITNESS_COMMITMENT) {
        CScript script;
        script.resize(MINIMUM_WITNESS_COMMITMENT);
        const unsigned char header[]{OP_RETURN, 0x24, 0xaa, 0x21, 0xa9, 0xed};
        std::copy(std::begin(header), std::end(header), script.begin());
        coinbase.vout.emplace_back(0, script);
        index = coinbase.vout.size() - 1;
    }
    block.vtx[0] = MakeTransactionRef(coinbase);
    uint256 commitment{BlockWitnessMerkleRoot(block)};
    CHash256().Write(commitment).Write(coinbase.vin[0].scriptWitness.stack[0]).Finalize(commitment);
    std::copy(commitment.begin(), commitment.end(), coinbase.vout[index].scriptPubKey.begin() + 6);
    block.vtx[0] = MakeTransactionRef(std::move(coinbase));
    block.hashMerkleRoot = BlockMerkleRoot(block);
}

} // namespace pos
