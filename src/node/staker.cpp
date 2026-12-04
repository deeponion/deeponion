// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <node/staker.h>

#include <chain.h>
#include <consensus/validation.h>
#include <kernel/chainparams.h>
#include <node/context.h>
#include <node/miner.h>
#include <node/mining_args.h>
#include <pos/difficulty.h>
#include <policy/policy.h>
#include <pos/kernel.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <sync.h>
#include <txmempool.h>
#include <util/check.h>
#include <validation.h>

#include <vector>

namespace node {

std::optional<StakeContext> GetStakeContext(NodeContext& node)
{
    ChainstateManager& chainman{*Assert(node.chainman)};
    LOCK(::cs_main);
    const CBlockIndex* tip{chainman.ActiveTip()};
    if (!tip || !pos::HasStakeModifier(*tip)) return std::nullopt;
    return StakeContext{
        .prev_hash = tip->GetBlockHash(),
        .height = tip->nHeight + 1,
        .modifier = tip->nStakeModifier,
        .nbits = pos::GetNextPoSTarget(tip, chainman.GetConsensus()),
        .median_time_past = tip->GetMedianTimePast(),
    };
}

std::optional<StakeBlockTemplate> CreateStakeBlockTemplate(NodeContext& node, const uint256& prev_hash)
{
    ChainstateManager& chainman{*Assert(node.chainman)};
    BlockCreateOptions options;
    // The coinbase output and the PoW-shaped template are replaced below, so
    // the template is checked when the staked block is.
    options.test_block_validity = false;
    options.block_reserved_weight = node.mining_args.block_reserved_weight.value_or(DEFAULT_BLOCK_RESERVED_WEIGHT) + STAKE_RESERVED_WEIGHT;
    options = MergeMiningOptions(options, node.mining_args);
    std::unique_ptr<CBlockTemplate> tmpl{BlockAssembler{chainman.ActiveChainstate(), node.mempool.get(), options}.CreateNewBlock()};
    if (!tmpl || tmpl->block.hashPrevBlock != prev_hash) return std::nullopt;

    StakeBlockTemplate result{.block = std::move(tmpl->block)};
    for (const CAmount fee : tmpl->vTxFees) result.fees += fee;

    // A PoS block's coinbase pays nothing: keep only its witness commitment.
    CMutableTransaction coinbase{*result.block.vtx[0]};
    const int commitment{GetWitnessCommitmentIndex(result.block)};
    std::vector<CTxOut> outputs;
    if (commitment != NO_WITNESS_COMMITMENT) outputs.push_back(coinbase.vout[commitment]);
    if (outputs.empty()) outputs.emplace_back(0, CScript() << OP_RETURN);
    coinbase.vout = std::move(outputs);
    result.block.vtx[0] = MakeTransactionRef(std::move(coinbase));

    result.block.nVersion |= BLOCK_VERSION_POS_BIT;
    {
        LOCK(::cs_main);
        const CBlockIndex* prev{chainman.m_blockman.LookupBlockIndex(prev_hash)};
        if (!prev) return std::nullopt;
        result.block.nBits = pos::GetNextPoSTarget(prev, chainman.GetConsensus());
    }
    result.block.nNonce = 0;
    return result;
}

} // namespace node
