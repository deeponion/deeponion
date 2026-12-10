// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_WALLET_COLDSTAKE_H
#define BITCOIN_WALLET_COLDSTAKE_H

#include <key.h>
#include <pubkey.h>
#include <wallet/wallet.h>

#include <optional>
#include <vector>

class CScript;

/**
 * DeepOnion: which of a wallet's outputs it can stake, and which it can stake
 * but not spend (cold staking, src/pos/coldstake.h). Used by staking
 * (wallet/stake.h), coin selection and balances.
 */
namespace wallet {

/** The cold-staking data of a P2TR script the wallet knows the tree of: the
 *  keys that can spend it (owners: the internal key and the keys of its
 *  single-key leaves, pk()) and the staker keys of its cold-staking leaves. */
struct ColdStakeData {
    std::vector<XOnlyPubKey> owners;
    std::vector<XOnlyPubKey> stakers;
};

std::optional<ColdStakeData> GetColdStakeData(const CWallet& wallet, const CScript& script) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

/** Whether the wallet can sign a PoS block for an output with this script:
 *  P2PKH and P2WPKH outputs of its own, and cold-staking outputs whose staker
 *  key it holds. */
bool CanStake(const CWallet& wallet, const CScript& script) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

/** Whether the wallet can stake an output with this script but not spend it:
 *  a cold-staking output delegated to it, none of whose owner keys it holds.
 *  Such coins are left out of its balance and coin selection. */
bool IsStakeOnly(const CWallet& wallet, const CScript& script) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

/** The private key of pubkey, if the wallet holds it (imported or derived from
 *  one of its descriptors) and is unlocked. */
std::optional<CKey> GetPrivateKey(const CWallet& wallet, const CPubKey& pubkey) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

/** The private key of an x-only key, of either parity. */
std::optional<CKey> GetPrivateKey(const CWallet& wallet, const XOnlyPubKey& xonly) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

} // namespace wallet

#endif // BITCOIN_WALLET_COLDSTAKE_H
