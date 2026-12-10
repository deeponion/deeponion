// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

// DeepOnion: staking and cold-staking RPCs (wallet/stake.h).

#include <addresstype.h>
#include <arith_uint256.h>
#include <chainparams.h>
#include <core_io.h>
#include <interfaces/chain.h>
#include <key.h>
#include <key_io.h>
#include <outputtype.h>
#include <pos/coldstake.h>
#include <rpc/util.h>
#include <script/descriptor.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <wallet/coldstake.h>
#include <wallet/context.h>
#include <wallet/rpc/util.h>
#include <wallet/stake.h>
#include <wallet/wallet.h>

#include <univalue.h>

#include <cmath>

namespace wallet {
namespace {

Staker& EnsureStaker(const JSONRPCRequest& request)
{
    WalletContext& context{EnsureWalletContext(request.context)};
    if (!context.staker) throw JSONRPCError(RPC_INTERNAL_ERROR, "Staking is not available");
    return *context.staker;
}

double TargetToDouble(uint32_t nbits)
{
    arith_uint256 target;
    target.SetCompact(nbits);
    return target.getdouble();
}

/** The x-only key of a hex public key (33-byte compressed or 32-byte x-only). */
XOnlyPubKey ParseStakerKey(const UniValue& value)
{
    const std::string hex{value.get_str()};
    if (!IsHex(hex)) throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Staker key must be hex");
    const std::vector<unsigned char> data{ParseHex(hex)};
    if (data.size() == 32) {
        XOnlyPubKey key{data};
        if (key.IsFullyValid()) return key;
    } else if (data.size() == CPubKey::COMPRESSED_SIZE) {
        CPubKey key{data};
        if (key.IsFullyValid()) return XOnlyPubKey{key};
    }
    throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Staker key must be a valid 33-byte compressed or 32-byte x-only public key");
}

} // namespace

RPCMethod getstakinginfo()
{
    return RPCMethod{
        "getstakinginfo",
        "Returns the staking state of the node and the stake weight of this wallet.\n",
        {},
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::BOOL, "enabled", "whether staking is switched on (-staking, setstaking)"},
                {RPCResult::Type::BOOL, "staking", "whether this wallet is looking for kernels now"},
                {RPCResult::Type::STR, "status", "why the node is not looking for kernels, if it is not"},
                {RPCResult::Type::STR_AMOUNT, "weight", "total value of the coins this wallet can stake now"},
                {RPCResult::Type::STR_AMOUNT, "delegated", "part of weight delegated to this wallet by other owners (cold staking)"},
                {RPCResult::Type::NUM, "difficulty", "proof-of-stake difficulty of the next block"},
                {RPCResult::Type::STR_AMOUNT, "netstakeweight", "estimated value staking on the network"},
                {RPCResult::Type::NUM, "expectedtime", "expected seconds until this wallet stakes a block (0 without weight)"},
            }},
        RPCExamples{HelpExampleCli("getstakinginfo", "") + HelpExampleRpc("getstakinginfo", "")},
        [](const RPCMethod& self, const JSONRPCRequest& request) -> UniValue {
            const std::shared_ptr<const CWallet> pwallet{GetWalletForJSONRPCRequest(request)};
            if (!pwallet) return UniValue::VNULL;
            pwallet->BlockUntilSyncedToCurrentChain();
            const Staker& staker{EnsureStaker(request)};
            const Consensus::Params& params{Params().GetConsensus()};

            const StakeWeight weight{GetStakeWeight(*pwallet, staker.Options())};
            const auto ctx{pwallet->chain().getStakeContext()};
            const double target{ctx ? TargetToDouble(ctx->nbits) : 0};
            const double limit{TargetToDouble(UintToArith256(params.pos.pos_limit).GetCompact())};
            const double spacing{static_cast<double>(params.pos.pos_target_spacing.count())};
            const double granularity{static_cast<double>(params.pos.stake_timestamp_granularity.count())};
            // A coin of value v meets the target with probability v * target / 2^256
            // per attempt, with one attempt per granularity: the network finds
            // one block per spacing when its total value is this.
            const double net_weight{target > 0 ? std::ldexp(1.0, 256) * granularity / (target * spacing) : 0};
            const bool locked{pwallet->IsLocked()};
            std::string status{staker.GetStatus()};
            if (!staker.IsEnabled()) status = "staking is off";
            else if (locked) status = "wallet locked";
            else if (pwallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) status = "wallet has no private keys";
            else if (weight.weight == 0 && status.empty()) status = "no coins to stake";

            UniValue result{UniValue::VOBJ};
            result.pushKV("enabled", staker.IsEnabled());
            result.pushKV("staking", status.empty());
            result.pushKV("status", status);
            result.pushKV("weight", ValueFromAmount(weight.weight));
            result.pushKV("delegated", ValueFromAmount(weight.delegated));
            result.pushKV("difficulty", target > 0 ? limit / target : 0.0);
            result.pushKV("netstakeweight", ValueFromAmount(static_cast<CAmount>(std::min(net_weight, static_cast<double>(MAX_MONEY)))));
            result.pushKV("expectedtime", weight.weight > 0 ? static_cast<int64_t>(spacing * net_weight / weight.weight) : 0);
            return result;
        },
    };
}

RPCMethod setstaking()
{
    return RPCMethod{
        "setstaking",
        "Switches staking on or off for all loaded wallets (until restart; see -staking).\n",
        {
            {"enabled", RPCArg::Type::BOOL, RPCArg::Optional::NO, "true to stake, false to stop"},
        },
        RPCResult{RPCResult::Type::BOOL, "", "whether staking is now on"},
        RPCExamples{HelpExampleCli("setstaking", "true") + HelpExampleRpc("setstaking", "true")},
        [](const RPCMethod& self, const JSONRPCRequest& request) -> UniValue {
            Staker& staker{EnsureStaker(request)};
            staker.SetEnabled(request.params[0].get_bool());
            return staker.IsEnabled();
        },
    };
}

RPCMethod generatestake()
{
    return RPCMethod{
        "generatestake",
        "Stake blocks from this wallet's coins immediately, at the first timestamps whose kernels meet the target (regtest only).\n",
        {
            {"nblocks", RPCArg::Type::NUM, RPCArg::Default{1}, "How many blocks to stake."},
        },
        RPCResult{
            RPCResult::Type::ARR, "", "hashes of the staked blocks",
            {
                {RPCResult::Type::STR_HEX, "", "blockhash"},
            }},
        RPCExamples{HelpExampleCli("generatestake", "1") + HelpExampleRpc("generatestake", "1")},
        [](const RPCMethod& self, const JSONRPCRequest& request) -> UniValue {
            const std::shared_ptr<CWallet> pwallet{GetWalletForJSONRPCRequest(request)};
            if (!pwallet) return UniValue::VNULL;
            if (Params().GetChainType() != ChainType::REGTEST) {
                throw JSONRPCError(RPC_METHOD_NOT_FOUND, "generatestake is only available on regtest");
            }
            EnsureWalletIsUnlocked(*pwallet);
            const Staker& staker{EnsureStaker(request)};
            const int nblocks{request.params[0].isNull() ? 1 : request.params[0].getInt<int>()};
            UniValue result{UniValue::VARR};
            for (int i = 0; i < nblocks; ++i) {
                pwallet->BlockUntilSyncedToCurrentChain();
                std::string error;
                const auto hash{StakeBlockNow(*pwallet, staker.Options(), error)};
                if (!hash) throw JSONRPCError(RPC_MISC_ERROR, "Cannot stake a block: " + error);
                result.push_back(hash->GetHex());
            }
            return result;
        },
    };
}

RPCMethod delegatestakeaddress()
{
    return RPCMethod{
        "delegatestakeaddress",
        "Returns a new cold-staking address of this wallet (the owner) whose coins the given staker key may stake.\n"
        "Coins sent to it stay this wallet's: only it can spend them. The staker stakes them after importing the returned\n"
        "descriptor with importstakedelegation; the rewards go to the same address. Back up the wallet after this call.\n"
        "The address has no key path (its internal key is the unspendable NUMS point): the owner spends through a leaf\n"
        "of their own.\n",
        {
            {"stakerkey", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "The staker's public key (33-byte compressed or 32-byte x-only hex)."},
            {"label", RPCArg::Type::STR, RPCArg::Default{""}, "A label for the address."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR, "address", "the cold-staking address"},
                {RPCResult::Type::STR, "descriptor", "its public descriptor, tr(NUMS,{pk(OWNER),stake(STAKER)}), for the staker"},
            }},
        RPCExamples{HelpExampleCli("delegatestakeaddress", "\"02f9308a019258c31049344f85f89d5229b531c845836f99b08601f113bce036f9\"")},
        [](const RPCMethod& self, const JSONRPCRequest& request) -> UniValue {
            const std::shared_ptr<CWallet> pwallet{GetWalletForJSONRPCRequest(request)};
            if (!pwallet) return UniValue::VNULL;
            CWallet& wallet{*pwallet};
            if (wallet.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "The owner's wallet needs private keys");
            }
            const XOnlyPubKey staker{ParseStakerKey(request.params[0])};
            const std::string label{LabelFromValue(request.params[1].isNull() ? UniValue{""} : request.params[1])};

            LOCK(wallet.cs_wallet);
            EnsureWalletIsUnlocked(wallet);
            // The owner key: a fresh key from the wallet's own (HD) chain.
            const auto dest{wallet.GetNewChangeDestination(OutputType::BECH32)};
            if (!dest) throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, util::ErrorString(dest).original);
            const auto* keyhash{std::get_if<WitnessV0KeyHash>(&*dest)};
            std::optional<CKey> owner;
            if (keyhash) {
                const std::unique_ptr<SigningProvider> solving{wallet.GetSolvingProvider(GetScriptForDestination(*dest))};
                CPubKey pubkey;
                if (solving && solving->GetPubKey(ToKeyID(*keyhash), pubkey)) owner = GetPrivateKey(wallet, pubkey);
            }
            if (!owner) throw JSONRPCError(RPC_WALLET_ERROR, "Cannot get a new owner key");

            FlatSigningProvider keys;
            std::string error;
            auto descs{Parse(strprintf("tr(%s,{pk(%s),stake(%s)})", HexStr(XOnlyPubKey::NUMS_H), EncodeSecret(*owner), HexStr(staker)),
                             keys, error, /*require_checksum=*/false)};
            if (descs.size() != 1) throw JSONRPCError(RPC_INTERNAL_ERROR, error);
            WalletDescriptor w_desc{std::move(descs[0]), static_cast<uint64_t>(GetTime()), /*range_start=*/0, /*range_end=*/0, /*next_index=*/0};
            const auto spkm{wallet.AddWalletDescriptor(w_desc, keys, label, /*internal=*/false)};
            if (!spkm) throw JSONRPCError(RPC_WALLET_ERROR, util::ErrorString(spkm).original);
            wallet.ConnectScriptPubKeyManNotifiers();

            std::vector<CScript> scripts;
            FlatSigningProvider out;
            CHECK_NONFATAL(w_desc.descriptor->Expand(0, DUMMY_SIGNING_PROVIDER, scripts, out) && scripts.size() == 1);
            CTxDestination address;
            CHECK_NONFATAL(ExtractDestination(scripts[0], address));
            wallet.SetAddressBook(address, label, AddressPurpose::RECEIVE);

            UniValue result{UniValue::VOBJ};
            result.pushKV("address", EncodeDestination(address));
            result.pushKV("descriptor", w_desc.descriptor->ToString());
            return result;
        },
    };
}

RPCMethod importstakedelegation()
{
    return RPCMethod{
        "importstakedelegation",
        "Imports a cold-staking descriptor from an owner (delegatestakeaddress) whose staker key belongs to this wallet,\n"
        "so this wallet stakes its coins. It cannot spend them: they do not count in its balance.\n",
        {
            {"descriptor", RPCArg::Type::STR, RPCArg::Optional::NO, "The owner's public descriptor, as delegatestakeaddress returns it."},
            {"rescan", RPCArg::Type::BOOL, RPCArg::Default{true}, "Rescan the chain for the delegated coins."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR, "address", "the delegated cold-staking address"},
            }},
        RPCExamples{HelpExampleCli("importstakedelegation", "\"tr(...,stake(...))#checksum\"")},
        [](const RPCMethod& self, const JSONRPCRequest& request) -> UniValue {
            const std::shared_ptr<CWallet> pwallet{GetWalletForJSONRPCRequest(request)};
            if (!pwallet) return UniValue::VNULL;
            CWallet& wallet{*pwallet};
            if (wallet.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "The staker's wallet needs private keys");
            }
            const bool rescan{request.params[1].isNull() || request.params[1].get_bool()};

            WalletRescanReserver reserver(wallet);
            if (rescan && !reserver.reserve(/*with_passphrase=*/true)) {
                throw JSONRPCError(RPC_WALLET_ERROR, "Wallet is currently rescanning. Abort existing rescan or wait.");
            }
            wallet.BlockUntilSyncedToCurrentChain();
            LOCK(wallet.m_relock_mutex);

            CTxDestination address;
            {
                LOCK(wallet.cs_wallet);
                EnsureWalletIsUnlocked(wallet);

                // Parse the public descriptor and find its cold-staking leaf.
                FlatSigningProvider pub_keys;
                std::string error;
                auto descs{Parse(request.params[0].get_str(), pub_keys, error, /*require_checksum=*/false)};
                if (descs.size() != 1 || descs[0]->IsRange()) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, error.empty() ? "Expected a single, non-ranged descriptor" : error);
                }
                std::vector<CScript> scripts;
                FlatSigningProvider out;
                if (!descs[0]->Expand(0, pub_keys, scripts, out) || scripts.size() != 1) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Cannot expand the descriptor");
                }
                std::vector<std::vector<unsigned char>> solutions;
                TaprootSpendData spend;
                if (Solver(scripts[0], solutions) != TxoutType::WITNESS_V1_TAPROOT ||
                    !out.GetTaprootSpendData(XOnlyPubKey{solutions[0]}, spend)) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Not a taproot descriptor");
                }
                std::optional<CKey> staker_key;
                XOnlyPubKey staker;
                for (const auto& [leaf, control_blocks] : spend.scripts) {
                    const auto key{leaf.second == TAPROOT_LEAF_TAPSCRIPT ? pos::MatchColdStakeLeaf(leaf.first) : std::nullopt};
                    if (!key) continue;
                    staker_key = GetPrivateKey(wallet, *key);
                    if (staker_key) {
                        staker = *key;
                        break;
                    }
                }
                if (!staker_key) throw JSONRPCError(RPC_WALLET_ERROR, "The descriptor has no cold-staking leaf for a key of this wallet");

                // Import it with the staker's private key, so the wallet can sign coinstakes.
                std::string desc{descs[0]->ToString()};
                desc = desc.substr(0, desc.find('#'));
                const std::string leaf{"stake(" + HexStr(staker) + ")"};
                const size_t pos{desc.find(leaf)};
                if (pos == std::string::npos) throw JSONRPCError(RPC_INVALID_PARAMETER, "Unsupported descriptor: the staker key must be given as hex");
                desc.replace(pos, leaf.size(), "stake(" + EncodeSecret(*staker_key) + ")");
                FlatSigningProvider keys;
                auto priv_descs{Parse(desc, keys, error, /*require_checksum=*/false)};
                CHECK_NONFATAL(priv_descs.size() == 1);
                WalletDescriptor w_desc{std::move(priv_descs[0]), /*creation_time=*/1, /*range_start=*/0, /*range_end=*/0, /*next_index=*/0};
                const auto spkm{wallet.AddWalletDescriptor(w_desc, keys, /*label=*/"", /*internal=*/false)};
                if (!spkm) throw JSONRPCError(RPC_WALLET_ERROR, util::ErrorString(spkm).original);
                wallet.ConnectScriptPubKeyManNotifiers();
                wallet.RefreshAllTXOs();
                CHECK_NONFATAL(ExtractDestination(scripts[0], address));
            }
            if (rescan) {
                wallet.RescanFromTime(/*startTime=*/0, reserver);
                if (wallet.IsAbortingRescan()) throw JSONRPCError(RPC_MISC_ERROR, "Rescan aborted by user.");
            }

            UniValue result{UniValue::VOBJ};
            result.pushKV("address", EncodeDestination(address));
            return result;
        },
    };
}

} // namespace wallet
