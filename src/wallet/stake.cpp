// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <wallet/stake.h>

#include <addresstype.h>
#include <chainparams.h>
#include <common/args.h>
#include <consensus/params.h>
#include <interfaces/chain.h>
#include <key.h>
#include <logging.h>
#include <node/staker.h>
#include <outputtype.h>
#include <pos/kernel.h>
#include <pos/reward.h>
#include <pos/sign.h>
#include <pos/stake.h>
#include <script/interpreter.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <tinyformat.h>
#include <util/moneystr.h>
#include <util/result.h>
#include <util/thread.h>
#include <util/time.h>
#include <wallet/coincontrol.h>
#include <wallet/coldstake.h>
#include <wallet/context.h>
#include <wallet/spend.h>
#include <wallet/wallet.h>

#include <algorithm>
#include <map>
#include <memory>

namespace wallet {
namespace {

std::optional<CAmount> MoneyArg(const ArgsManager& args, const std::string& name, CAmount fallback)
{
    const auto value{args.GetArg(name)};
    if (!value) return fallback;
    return ParseMoney(*value);
}

/** The key that stakes outputs with this script, and a provider that signs
 *  them with it alone. That is the output's key for P2PK, P2PKH and P2WPKH,
 *  and a staker key for a cold-staking output, which is spent through its
 *  cold-staking leaf: the owner's key is left out even when the wallet has it,
 *  as the block is signed by the staker key the leaf reveals. */
struct StakeSigner {
    CKey key;
    FlatSigningProvider provider;
};

std::optional<StakeSigner> GetStakeSigner(const CWallet& wallet, const CScript& script) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    std::vector<std::vector<unsigned char>> solutions;
    std::optional<CKey> key;
    StakeSigner signer;
    switch (Solver(script, solutions)) {
    case TxoutType::PUBKEYHASH:
    case TxoutType::WITNESS_V0_KEYHASH: {
        const std::unique_ptr<SigningProvider> solving{wallet.GetSolvingProvider(script)};
        CPubKey pubkey;
        if (solving && solving->GetPubKey(CKeyID{uint160{solutions[0]}}, pubkey)) key = GetPrivateKey(wallet, pubkey);
        break;
    }
    case TxoutType::WITNESS_V1_TAPROOT: {
        const WitnessV1Taproot output{XOnlyPubKey{solutions[0]}};
        const std::unique_ptr<SigningProvider> solving{wallet.GetSolvingProvider(script)};
        TaprootBuilder builder;
        if (!solving || !solving->GetTaprootBuilder(output, builder)) return std::nullopt;
        signer.provider.tr_trees[output] = builder;
        if (const auto cold{GetColdStakeData(wallet, script)}) {
            for (const XOnlyPubKey& staker : cold->stakers) {
                if ((key = GetPrivateKey(wallet, staker))) break;
            }
        }
        break;
    }
    default:
        break;
    }
    if (!key) return std::nullopt;
    signer.key = std::move(*key);
    const CPubKey pubkey{signer.key.GetPubKey()};
    signer.provider.keys[pubkey.GetID()] = signer.key;
    signer.provider.pubkeys[pubkey.GetID()] = pubkey;
    return signer;
}

int64_t Now()
{
    return TicksSinceEpoch<std::chrono::seconds>(NodeClock::now());
}

} // namespace

StakeOptions StakeOptionsFromArgs(const ArgsManager& args)
{
    StakeOptions options;
    if (const auto amount{MoneyArg(args, "-reservebalance", DEFAULT_RESERVE_BALANCE)}) options.reserve_balance = *amount;
    if (const auto amount{MoneyArg(args, "-stakecombinethreshold", DEFAULT_STAKE_COMBINE_THRESHOLD)}) options.combine_threshold = *amount;
    if (const auto amount{MoneyArg(args, "-stakesplitthreshold", DEFAULT_STAKE_SPLIT_THRESHOLD)}) options.split_threshold = *amount;
    return options;
}

std::vector<StakeableCoin> GetStakeableCoins(const CWallet& wallet, int height, const StakeOptions& options)
{
    AssertLockHeld(wallet.cs_wallet);
    const Consensus::Params& params{Params().GetConsensus()};
    CCoinControl coin_control;
    coin_control.m_min_depth = 1;
    CoinFilterParams filter;
    filter.min_amount = std::max<CAmount>(1, params.pos.min_stake_amount);
    filter.include_stake_only = true;
    std::vector<StakeableCoin> coins;
    CAmount total{0};
    for (const COutput& output : AvailableCoins(wallet, &coin_control, /*feerate=*/std::nullopt, filter).All()) {
        const int coin_height{wallet.GetLastBlockHeight() - output.depth + 1};
        if (height - coin_height < params.pos.stake_min_depth) continue;
        if (!CanStake(wallet, output.txout.scriptPubKey)) continue;
        coins.push_back({output.outpoint, output.txout, coin_height});
        total += output.txout.nValue;
    }
    if (options.reserve_balance > 0) {
        // Keep the largest coins back first, so most of the stake stays.
        std::ranges::sort(coins, [](const StakeableCoin& a, const StakeableCoin& b) { return a.txout.nValue > b.txout.nValue; });
        CAmount kept{0};
        std::erase_if(coins, [&](const StakeableCoin& coin) {
            if (kept >= options.reserve_balance) return false;
            kept += coin.txout.nValue;
            return true;
        });
    }
    return coins;
}

StakeWeight GetStakeWeight(const CWallet& wallet, const StakeOptions& options)
{
    LOCK(wallet.cs_wallet);
    StakeWeight result;
    for (const StakeableCoin& coin : GetStakeableCoins(wallet, wallet.GetLastBlockHeight() + 1, options)) {
        result.weight += coin.txout.nValue;
        if (IsStakeOnly(wallet, coin.txout.scriptPubKey)) result.delegated += coin.txout.nValue;
    }
    return result;
}

std::optional<CBlock> CreateStakeBlock(CWallet& wallet, const node::StakeContext& ctx, uint32_t time, const StakeOptions& options, std::string& error)
{
    const Consensus::Params& params{Params().GetConsensus()};
    if (time % params.pos.stake_timestamp_granularity.count() != 0 || time <= ctx.median_time_past) {
        error = "invalid stake time";
        return std::nullopt;
    }

    std::vector<StakeableCoin> coins;
    {
        LOCK(wallet.cs_wallet);
        if (wallet.GetLastBlockHash() != ctx.prev_hash) {
            error = "wallet not synced with the tip";
            return std::nullopt;
        }
        coins = GetStakeableCoins(wallet, ctx.height, options);
    }
    if (coins.empty()) {
        error = "no coins to stake";
        return std::nullopt;
    }

    // The kernel: one hash per coin.
    const auto kernel{std::ranges::find_if(coins, [&](const StakeableCoin& coin) {
        return pos::CheckKernelTarget(pos::ComputeKernelHash(ctx.modifier, coin.outpoint, time), coin.txout.nValue, ctx.nbits, params);
    })};
    if (kernel == coins.end()) {
        error = "no kernel";
        return std::nullopt;
    }

    std::optional<node::StakeBlockTemplate> tmpl{wallet.chain().createStakeBlockTemplate(ctx.prev_hash)};
    if (!tmpl) {
        error = "the tip changed";
        return std::nullopt;
    }

    // The coinstake: the kernel, then smaller coins of the same script while
    // the total stays below the combine threshold.
    const CScript& script{kernel->txout.scriptPubKey};
    std::vector<CTxOut> spent{kernel->txout};
    CMutableTransaction coinstake;
    coinstake.vin.emplace_back(kernel->outpoint);
    CAmount total{kernel->txout.nValue};
    for (const StakeableCoin& coin : coins) {
        if (coinstake.vin.size() >= MAX_STAKE_INPUTS) break;
        if (coin.outpoint == kernel->outpoint || coin.txout.scriptPubKey != script) continue;
        if (coin.txout.nValue >= options.combine_threshold || total + coin.txout.nValue >= options.combine_threshold) continue;
        coinstake.vin.emplace_back(coin.outpoint);
        spent.push_back(coin.txout);
        total += coin.txout.nValue;
    }
    // The template's transactions must not spend the coinstake's inputs.
    for (const CTransactionRef& tx : tmpl->block.vtx) {
        for (const CTxIn& in : tx->vin) {
            if (std::ranges::any_of(coinstake.vin, [&](const CTxIn& stake_in) { return stake_in.prevout == in.prevout; })) {
                error = "a stake input is spent in the mempool";
                return std::nullopt;
            }
        }
    }
    // The stake key, and where the stake goes: a cold-staking stake back to
    // its script, as it must; others to a fresh address, so that a key the
    // coinstake reveals does not stay on chain with coins behind it (spec 3.10).
    std::optional<StakeSigner> signer;
    CScript pay_to{script};
    {
        LOCK(wallet.cs_wallet);
        if (wallet.IsLocked()) {
            error = "wallet locked";
            return std::nullopt;
        }
        signer = GetStakeSigner(wallet, script);
        if (signer && !script.IsPayToTaproot()) {
            const auto dest{wallet.GetNewChangeDestination(OutputType::BECH32)};
            if (!dest) {
                error = "cannot get a new address: " + util::ErrorString(dest).original;
                return std::nullopt;
            }
            pay_to = GetScriptForDestination(*dest);
        }
    }
    if (!signer) {
        error = "no key to stake with";
        return std::nullopt;
    }

    total += pos::GetPoSReward(ctx.height, params) + tmpl->fees;
    coinstake.vout.emplace_back(0, CScript{});
    if (options.split_threshold > 0 && total >= 2 * options.split_threshold) {
        coinstake.vout.emplace_back(total / 2, pay_to);
        coinstake.vout.emplace_back(total - total / 2, pay_to);
    } else {
        coinstake.vout.emplace_back(total, pay_to);
    }

    // Sign the coinstake, then the block, with the stake key.
    PrecomputedTransactionData txdata;
    txdata.Init(coinstake, std::vector<CTxOut>{spent}, /*force=*/true);
    for (size_t i = 0; i < coinstake.vin.size(); ++i) {
        SignatureData sigdata;
        if (!ProduceSignature(signer->provider, MutableTransactionSignatureCreator(coinstake, i, spent[i].nValue, &txdata, SignOptions{}), script, sigdata)) {
            error = "cannot sign the coinstake";
            return std::nullopt;
        }
        UpdateInput(coinstake.vin[i], sigdata);
    }
    CBlock block{std::move(tmpl->block)};
    pos::FinishStakeBlock(block, MakeTransactionRef(std::move(coinstake)), time);
    if (!pos::SignBlock(block, signer->key)) {
        error = "cannot sign the block";
        return std::nullopt;
    }
    return block;
}

std::optional<uint256> StakeBlockNow(CWallet& wallet, const StakeOptions& options, std::string& error)
{
    const Consensus::Params& params{Params().GetConsensus()};
    const auto ctx{wallet.chain().getStakeContext()};
    if (!ctx) {
        error = "no tip to stake on";
        return std::nullopt;
    }
    {
        // Let the wallet catch up with the tip first.
        LOCK(wallet.cs_wallet);
        if (wallet.GetLastBlockHash() != ctx->prev_hash) {
            error = "wallet not synced with the tip";
            return std::nullopt;
        }
    }
    const int64_t granularity{params.pos.stake_timestamp_granularity.count()};
    const int64_t now{Now()};
    int64_t time{std::max(now, ctx->median_time_past + 1)};
    time += (granularity - time % granularity) % granularity;
    for (; time <= now + params.pos.max_future_block_time.count(); time += granularity) {
        std::optional<CBlock> block{CreateStakeBlock(wallet, *ctx, time, options, error)};
        if (!block) {
            if (error == "no kernel") continue;
            return std::nullopt;
        }
        std::string reason;
        if (!wallet.chain().submitStakeBlock(*block, reason)) {
            error = "block rejected: " + reason;
            return std::nullopt;
        }
        return block->GetHash();
    }
    error = "no kernel found up to the future-time limit";
    return std::nullopt;
}

Staker::Staker(WalletContext& context)
    : m_context{context},
      m_options{StakeOptionsFromArgs(*Assert(context.args))},
      m_enabled{context.args->GetBoolArg("-staking", DEFAULT_STAKING && Params().GetChainType() != ChainType::REGTEST)}
{
}

Staker::~Staker()
{
    Stop();
}

void Staker::Start()
{
    if (m_thread.joinable()) return;
    m_interrupt.reset();
    m_thread = std::thread(&util::TraceThread, "stake", [this] { ThreadStake(); });
}

void Staker::Stop()
{
    m_interrupt();
    if (m_thread.joinable()) m_thread.join();
}

std::string Staker::GetStatus() const
{
    LOCK(m_mutex);
    return m_status;
}

void Staker::ThreadStake()
{
    while (m_interrupt.sleep_for(STAKE_INTERVAL)) {
        if (!m_enabled) continue;
        TryStake();
    }
}

void Staker::TryStake()
{
    interfaces::Chain& chain{*Assert(m_context.chain)};
    const auto set_status{[&](std::string status) { LOCK(m_mutex); m_status = std::move(status); }};
    if (chain.isInitialBlockDownload()) return set_status("the node is syncing");
    const auto ctx{chain.getStakeContext()};
    if (!ctx) return set_status("no tip");

    // One attempt per tip and timestamp: the kernel depends on nothing else.
    const int64_t granularity{Params().GetConsensus().pos.stake_timestamp_granularity.count()};
    const int64_t now{Now()};
    const uint32_t time = now - now % granularity;
    if (time <= ctx->median_time_past) return set_status("waiting for the time to pass the tip's median time");
    {
        LOCK(m_mutex);
        if (ctx->prev_hash == m_last_tip && time <= m_last_time) return;
        m_last_tip = ctx->prev_hash;
        m_last_time = time;
    }

    std::string status{"no wallet can stake"};
    for (const std::shared_ptr<CWallet>& wallet : GetWallets(m_context)) {
        if (wallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) continue;
        if (wallet->IsLocked()) {
            status = "wallet locked";
            continue;
        }
        std::string error;
        std::optional<CBlock> block{CreateStakeBlock(*wallet, *ctx, time, m_options, error)};
        if (!block) {
            if (error == "no kernel") status.clear();
            else if (error == "no coins to stake") {
                if (status == "no wallet can stake") status = error;
            } else if (error != "wallet not synced with the tip") status = error;
            continue;
        }
        std::string reason;
        if (chain.submitStakeBlock(*block, reason)) {
            wallet->WalletLogPrintf("Staked block %s at height %d\n", block->GetHash().ToString(), ctx->height);
            status.clear();
        } else {
            wallet->WalletLogPrintf("Staked block %s rejected: %s\n", block->GetHash().ToString(), reason);
            status = "staked block rejected: " + reason;
        }
        break;
    }
    set_status(std::move(status));
}

} // namespace wallet
