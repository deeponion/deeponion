// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

// DeepOnion: network identity, fork-point removal and PoS parameters
// (doc/deeponion-porting-plan.md, sections 2-4).

#include <chainparams.h>
#include <chainparamsbase.h>
#include <clientversion.h>
#include <common/args.h>
#include <consensus/params.h>
#include <deploymentstatus.h>
#include <key.h>
#include <key_io.h>
#include <policy/feerate.h>
#include <pos/params.h>
#include <pubkey.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/fs_helpers.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <string>

BOOST_FIXTURE_TEST_SUITE(deeponion_chainparams_tests, BasicTestingSetup)

namespace {
struct Identity {
    ChainType chain;
    std::string magic;
    uint16_t p2p_port;
    uint16_t rpc_port;
    unsigned char p2pkh, p2sh, wif;
    std::string hrp;
    std::string genesis;
    uint32_t genesis_time;
};

const std::string GENESIS_MERKLE{"b864260c6ea36b699e9e8bec0249f4fe836a0b8d264dc236728008c337115a70"};

// The signet entry has no fixed magic: it's derived from the challenge.
const Identity IDENTITIES[]{
    {ChainType::MAIN, "4f4e494f", 27776, 32027, 90, 63, 218, "on", "00000193f770e97bcdcbf7f8344a5d62ed5ced23ae5b8266365b6ce4befa7907", 1796342400},
    {ChainType::TESTNET, "4f4e4954", 31903, 27613, 127, 125, 255, "to", "000000c7865047d5632a6b57d3a82482c03a23d594a19223383a83e51066aac8", 1796342401},
    {ChainType::TESTNET4, "4f4e4934", 21831, 25457, 127, 125, 255, "to", "000001d16323550ab5e2e4723e43092b2f5f9f96c7a1b42ae62ebb4157db6d56", 1796342402},
    {ChainType::SIGNET, "", 32189, 28459, 127, 125, 255, "to", "000000460d2aed88bb348827a9350c30214a769b8479a7eea27687015e719c2d", 1796342403},
    {ChainType::REGTEST, "4f4e4952", 30880, 21879, 127, 125, 255, "onrt", "2855b741116f73314e90c0c86b6e2310469d2c4b27ff33952eb23fb887a17112", 1767225600},
};
} // namespace

BOOST_AUTO_TEST_CASE(network_identity)
{
    for (const auto& id : IDENTITIES) {
        BOOST_TEST_CONTEXT(ChainTypeToString(id.chain))
        {
            const auto params{CreateChainParams(*m_node.args, id.chain)};
            const auto& genesis{params->GenesisBlock()};
            BOOST_CHECK_EQUAL(genesis.GetHash().ToString(), id.genesis);
            BOOST_CHECK_EQUAL(params->GetConsensus().hashGenesisBlock.ToString(), id.genesis);
            BOOST_CHECK_EQUAL(genesis.hashMerkleRoot.ToString(), GENESIS_MERKLE);
            BOOST_CHECK_EQUAL(genesis.nTime, id.genesis_time);
            // The genesis output pays nothing to an unspendable script.
            BOOST_REQUIRE_EQUAL(genesis.vtx.size(), 1U);
            BOOST_REQUIRE_EQUAL(genesis.vtx[0]->vout.size(), 1U);
            BOOST_CHECK_EQUAL(genesis.vtx[0]->vout[0].nValue, 0);
            BOOST_CHECK(genesis.vtx[0]->vout[0].scriptPubKey == CScript{} << OP_RETURN);

            if (!id.magic.empty()) {
                BOOST_CHECK_EQUAL(HexStr(params->MessageStart()), id.magic);
            }
            BOOST_CHECK_EQUAL(params->GetDefaultPort(), id.p2p_port);
            BOOST_CHECK_EQUAL(CreateBaseChainParams(id.chain)->RPCPort(), id.rpc_port);

            BOOST_CHECK(params->Base58Prefix(CChainParams::PUBKEY_ADDRESS) == std::vector<unsigned char>{id.p2pkh});
            BOOST_CHECK(params->Base58Prefix(CChainParams::SCRIPT_ADDRESS) == std::vector<unsigned char>{id.p2sh});
            BOOST_CHECK(params->Base58Prefix(CChainParams::SECRET_KEY) == std::vector<unsigned char>{id.wif});
            BOOST_CHECK_EQUAL(params->Bech32HRP(), id.hrp);

            // A new chain: no seeds and nothing to trust yet. (Regtest keeps
            // upstream's "dummySeed.invalid." placeholder for the tests.)
            if (id.chain != ChainType::REGTEST) BOOST_CHECK(params->DNSSeeds().empty());
            BOOST_CHECK(params->FixedSeeds().empty());
            BOOST_CHECK(params->GetConsensus().nMinimumChainWork == uint256{});
            BOOST_CHECK(params->GetConsensus().defaultAssumeValid == uint256{});
            if (id.chain != ChainType::REGTEST) {
                BOOST_CHECK(params->GetAvailableSnapshotHeights().empty());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(address_prefixes)
{
    CKey key{GenerateRandomKey()};
    const CPubKey pubkey{key.GetPubKey()};
    const CScript redeem{CScript{} << OP_TRUE};

    SelectParams(ChainType::MAIN);
    BOOST_CHECK_EQUAL(EncodeDestination(PKHash{pubkey})[0], 'd');
    BOOST_CHECK_EQUAL(EncodeDestination(ScriptHash{redeem})[0], 'S');
    BOOST_CHECK_EQUAL(EncodeSecret(key)[0], 'Z');
    BOOST_CHECK(EncodeDestination(WitnessV0KeyHash{pubkey}).starts_with("on1q"));
    BOOST_CHECK(EncodeDestination(WitnessV1Taproot{XOnlyPubKey{pubkey}}).starts_with("on1p"));

    for (const auto chain : {ChainType::TESTNET, ChainType::TESTNET4, ChainType::REGTEST}) {
        SelectParams(chain);
        BOOST_CHECK_EQUAL(EncodeDestination(PKHash{pubkey})[0], 't');
        BOOST_CHECK_EQUAL(EncodeDestination(ScriptHash{redeem})[0], 's');
        BOOST_CHECK(EncodeDestination(WitnessV0KeyHash{pubkey}).starts_with(chain == ChainType::REGTEST ? "onrt1q" : "to1q"));
    }

    // Bitcoin addresses are not valid DeepOnion addresses.
    SelectParams(ChainType::MAIN);
    BOOST_CHECK(!IsValidDestinationString("1BvBMSEYstWetqTFn5Au4m4GFg7xJaNVN2"));
    BOOST_CHECK(!IsValidDestinationString("bc1qar0srrr7xfkvy5l643lydnw9re59gtzzwf5mdq"));
    SelectParams(ChainType::REGTEST);
}

BOOST_AUTO_TEST_CASE(names)
{
    BOOST_CHECK_EQUAL(std::string{BITCOIN_CONF_FILENAME}, "DOnion.conf");
    BOOST_CHECK_EQUAL(CURRENCY_UNIT, "ONION2");
    BOOST_CHECK_EQUAL(UA_NAME, "DeepOnion");
#if !defined(WIN32) && !defined(__APPLE__)
    BOOST_CHECK_EQUAL(fs::PathToString(GetDefaultDataDir().filename()), ".DOnion");
#endif
}

BOOST_AUTO_TEST_CASE(no_fork_points)
{
    for (const auto& id : IDENTITIES) {
        BOOST_TEST_CONTEXT(ChainTypeToString(id.chain))
        {
            const auto& consensus{CreateChainParams(*m_node.args, id.chain)->GetConsensus()};
            BOOST_CHECK_EQUAL(consensus.DeploymentHeight(Consensus::DEPLOYMENT_SEGWIT), 0);
            for (const auto dep : {Consensus::DEPLOYMENT_HEIGHTINCB, Consensus::DEPLOYMENT_CLTV, Consensus::DEPLOYMENT_DERSIG, Consensus::DEPLOYMENT_CSV}) {
                BOOST_CHECK_EQUAL(consensus.DeploymentHeight(dep), 1);
            }
            BOOST_CHECK(consensus.enforce_BIP94);
            BOOST_CHECK_EQUAL(consensus.fPowAllowMinDifficultyBlocks, id.chain == ChainType::REGTEST);
        }
    }
}

BOOST_AUTO_TEST_CASE(signet_without_challenge)
{
    // There is no default signet: without -signetchallenge the params carry an
    // inert OP_TRUE placeholder (node startup rejects -signet without a challenge).
    CChainParams::SigNetOptions options;
    const auto params{CChainParams::SigNet(options)};
    BOOST_CHECK(params->GetConsensus().signet_blocks);
    BOOST_CHECK(params->GetConsensus().signet_challenge == std::vector<uint8_t>{OP_TRUE});
    BOOST_CHECK(params->DNSSeeds().empty());
}

BOOST_AUTO_TEST_CASE(pos_params)
{
    const auto& main_pos{CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus().pos};
    BOOST_CHECK_EQUAL(main_pos.pow_last_height, 20160);
    BOOST_CHECK_EQUAL(main_pos.PowReward(), 24'801'587'301);
    BOOST_CHECK_EQUAL(main_pos.PowPhaseTotal(), 499'999'999'988'160);
    BOOST_CHECK_EQUAL(main_pos.pos_halving_interval, 2'102'400);
    BOOST_CHECK_EQUAL(main_pos.PosBaseReward(), 475'646'879);
    BOOST_CHECK_EQUAL(main_pos.stake_min_depth, 1440);
    BOOST_CHECK_EQUAL(main_pos.min_stake_amount, COIN);
    BOOST_CHECK_EQUAL(main_pos.maturity, 100);
    BOOST_CHECK_EQUAL(main_pos.max_reorg_depth, 500);
    BOOST_CHECK_EQUAL(main_pos.max_future_block_time.count(), 120);
    BOOST_CHECK_EQUAL(main_pos.stake_timestamp_granularity.count(), 16);
    BOOST_CHECK(!main_pos.pos_no_retargeting);

    // The full schedule (PoW phase plus every PoS halving) stays within 25M.
    // (Regtest keeps Bitcoin's halving PoW schedule and a 1-coin PoS reward instead.)
    for (const auto chain : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4, ChainType::SIGNET}) {
        BOOST_TEST_CONTEXT(ChainTypeToString(chain))
        {
            const auto& pos{CreateChainParams(*m_node.args, chain)->GetConsensus().pos};
            CAmount total{pos.PowPhaseTotal()};
            for (int halvings{0}; halvings < 64; ++halvings) {
                total += (pos.PosBaseReward() >> halvings) * pos.pos_halving_interval;
            }
            BOOST_CHECK_LE(total, Consensus::PoSParams::MAX_SUPPLY);
            BOOST_CHECK_GT(total, Consensus::PoSParams::MAX_SUPPLY - COIN);
        }
    }
    const auto& reg_pos{CreateChainParams(*m_node.args, ChainType::REGTEST)->GetConsensus().pos};
    BOOST_CHECK(reg_pos.pos_no_retargeting);
    BOOST_CHECK_EQUAL(reg_pos.PowReward(), 50 * COIN);
    BOOST_CHECK_EQUAL(reg_pos.PosBaseReward(), COIN);
    BOOST_CHECK_EQUAL(reg_pos.stake_min_depth, 2);
    BOOST_CHECK_EQUAL(reg_pos.max_reorg_depth, 0);
    BOOST_CHECK_EQUAL(reg_pos.stake_timestamp_granularity.count(), 1);
}

BOOST_AUTO_TEST_SUITE_END()
