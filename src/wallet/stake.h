// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_WALLET_STAKE_H
#define BITCOIN_WALLET_STAKE_H

#include <consensus/amount.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <sync.h>
#include <uint256.h>
#include <util/threadinterrupt.h>
#include <wallet/wallet.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class ArgsManager;
namespace node {
struct StakeContext;
} // namespace node

/**
 * DeepOnion: staking from descriptor wallets (doc/deeponion-porting-plan.md,
 * Phase 4). The wallet looks for a kernel among its coins, builds and signs the
 * coinstake and the block, and hands the block to the node.
 *
 * Which coins a wallet can stake, and which it can stake but not spend (cold
 * staking): wallet/coldstake.h.
 */
namespace wallet {
struct WalletContext;

//! -staking default: on, except on regtest, where tests stake on demand.
static constexpr bool DEFAULT_STAKING{true};
//! -reservebalance default: no coins kept out of staking.
static constexpr CAmount DEFAULT_RESERVE_BALANCE{0};
//! -stakecombinethreshold default: coins of the kernel's script below this are
//! added to the coinstake while the total stays below it.
static constexpr CAmount DEFAULT_STAKE_COMBINE_THRESHOLD{100 * COIN};
//! -stakesplitthreshold default: a coinstake paying at least twice this pays
//! two outputs (0: never split).
static constexpr CAmount DEFAULT_STAKE_SPLIT_THRESHOLD{1000 * COIN};
//! Most inputs of a coinstake.
static constexpr int MAX_STAKE_INPUTS{10};
//! How often the staking thread looks for a kernel.
static constexpr std::chrono::milliseconds STAKE_INTERVAL{500};

struct StakeOptions {
    CAmount reserve_balance{DEFAULT_RESERVE_BALANCE};
    CAmount combine_threshold{DEFAULT_STAKE_COMBINE_THRESHOLD};
    CAmount split_threshold{DEFAULT_STAKE_SPLIT_THRESHOLD};
};

StakeOptions StakeOptionsFromArgs(const ArgsManager& args);

struct StakeableCoin {
    COutPoint outpoint;
    CTxOut txout;
    //! Height of the block that confirmed it.
    int height;
};

/** Coins the wallet may stake in a block at height (deep and large enough,
 *  stakeable, not locked), less those kept back by the reserve balance. */
std::vector<StakeableCoin> GetStakeableCoins(const CWallet& wallet, int height, const StakeOptions& options) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

struct StakeWeight {
    //! Total value of the coins the wallet may stake now.
    CAmount weight{0};
    //! Part of weight in stake-only (delegated) coins.
    CAmount delegated{0};
};

StakeWeight GetStakeWeight(const CWallet& wallet, const StakeOptions& options) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

/** Look for a kernel among the wallet's coins at this time on ctx's tip. If
 *  one is found, return the complete, signed PoS block. */
std::optional<CBlock> CreateStakeBlock(CWallet& wallet, const node::StakeContext& ctx, uint32_t time, const StakeOptions& options, std::string& error)
    EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

/** Stake one block on the node's tip now, trying every valid time from now up
 *  to the future-time limit (regtest's generatestake). Returns its hash. */
std::optional<uint256> StakeBlockNow(CWallet& wallet, const StakeOptions& options, std::string& error)
    EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

/** The staking thread: every STAKE_INTERVAL, while enabled, each loaded and
 *  unlocked wallet looks for a kernel at the current time on the node's tip. */
class Staker
{
public:
    explicit Staker(WalletContext& context);
    ~Staker();

    void Start();
    void Stop();

    void SetEnabled(bool enabled) { m_enabled = enabled; }
    bool IsEnabled() const { return m_enabled; }
    const StakeOptions& Options() const { return m_options; }

    //! Why the last attempt did not search for a kernel (empty if it did).
    std::string GetStatus() const EXCLUSIVE_LOCKS_REQUIRED(!m_mutex);

private:
    void ThreadStake();
    void TryStake() EXCLUSIVE_LOCKS_REQUIRED(!m_mutex);

    WalletContext& m_context;
    const StakeOptions m_options;
    std::atomic<bool> m_enabled;
    CThreadInterrupt m_interrupt;
    std::thread m_thread;

    mutable Mutex m_mutex;
    uint256 m_last_tip GUARDED_BY(m_mutex);
    uint32_t m_last_time GUARDED_BY(m_mutex){0};
    std::string m_status GUARDED_BY(m_mutex);
};

} // namespace wallet

#endif // BITCOIN_WALLET_STAKE_H
