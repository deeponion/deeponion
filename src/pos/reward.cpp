// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <pos/reward.h>

#include <consensus/params.h>

namespace pos {

CAmount GetPoWReward(int nHeight, const Consensus::Params& params)
{
    if (nHeight > params.pos.pow_last_height) return 0;
    const int halvings{nHeight / params.nSubsidyHalvingInterval};
    if (halvings >= 64) return 0;
    return params.pos.PowReward() >> halvings;
}

CAmount GetPoSReward(int nHeight, const Consensus::Params& params)
{
    if (nHeight <= params.pos.pow_last_height) return params.pos.PosBaseReward();
    const int halvings{(nHeight - params.pos.pow_last_height - 1) / params.pos.pos_halving_interval};
    if (halvings >= 64) return 0;
    return params.pos.PosBaseReward() >> halvings;
}

} // namespace pos
