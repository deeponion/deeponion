// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <wallet/coldstake.h>

#include <addresstype.h>
#include <pos/coldstake.h>
#include <pos/stake.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <sync.h>
#include <wallet/scriptpubkeyman.h>

#include <algorithm>
#include <memory>

namespace wallet {
namespace {

/** Whether any of the wallet's descriptors for script holds the private key
 *  of xonly (encrypted or not: this works on a locked wallet). */
bool HasPrivKey(const CWallet& wallet, const CScript& script, const XOnlyPubKey& xonly) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    for (ScriptPubKeyMan* spkm : wallet.GetScriptPubKeyMans(script)) {
        const auto* desc{dynamic_cast<const DescriptorScriptPubKeyMan*>(spkm)};
        if (!desc) continue;
        LOCK(desc->cs_desc_man);
        for (const CKeyID& id : xonly.GetKeyIDs()) {
            if (desc->HasPrivKey(id)) return true;
        }
    }
    return false;
}

bool HasStakerKey(const CWallet& wallet, const CScript& script, const ColdStakeData& cold) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    return std::ranges::any_of(cold.stakers, [&](const XOnlyPubKey& staker) { return HasPrivKey(wallet, script, staker); });
}

} // namespace

std::optional<ColdStakeData> GetColdStakeData(const CWallet& wallet, const CScript& script)
{
    AssertLockHeld(wallet.cs_wallet);
    std::vector<std::vector<unsigned char>> solutions;
    if (Solver(script, solutions) != TxoutType::WITNESS_V1_TAPROOT) return std::nullopt;
    const std::unique_ptr<SigningProvider> provider{wallet.GetSolvingProvider(script)};
    TaprootSpendData spend;
    if (!provider || !provider->GetTaprootSpendData(XOnlyPubKey{solutions[0]}, spend)) return std::nullopt;
    ColdStakeData data{.owners = {spend.internal_key}, .stakers = {}};
    for (const auto& [leaf, control_blocks] : spend.scripts) {
        if (leaf.second != TAPROOT_LEAF_TAPSCRIPT) continue;
        const std::vector<unsigned char>& bytes{leaf.first};
        if (const auto staker{pos::MatchColdStakeLeaf(bytes)}) {
            data.stakers.push_back(*staker);
        } else if (bytes.size() == 1 + 32 + 1 && bytes[0] == 32 && bytes[33] == OP_CHECKSIG) { // pk(KEY)
            data.owners.emplace_back(std::span{bytes}.subspan(1, 32));
        }
    }
    return data;
}

bool CanStake(const CWallet& wallet, const CScript& script)
{
    AssertLockHeld(wallet.cs_wallet);
    if (!pos::IsStakeScript(script)) return false;
    if (!script.IsPayToTaproot()) return wallet.IsMine(script);
    const auto cold{GetColdStakeData(wallet, script)};
    return cold && HasStakerKey(wallet, script, *cold);
}

bool IsStakeOnly(const CWallet& wallet, const CScript& script)
{
    AssertLockHeld(wallet.cs_wallet);
    if (!script.IsPayToTaproot()) return false;
    const auto cold{GetColdStakeData(wallet, script)};
    return cold && !cold->stakers.empty() && HasStakerKey(wallet, script, *cold) &&
           std::ranges::none_of(cold->owners, [&](const XOnlyPubKey& owner) { return HasPrivKey(wallet, script, owner); });
}

std::optional<CKey> GetPrivateKey(const CWallet& wallet, const CPubKey& pubkey)
{
    AssertLockHeld(wallet.cs_wallet);
    if (std::optional<CKey> key{wallet.GetKey(pubkey.GetID())}) return key;
    // Keys derived from an HD descriptor are not stored one by one.
    for (ScriptPubKeyMan* spkm : wallet.GetAllScriptPubKeyMans()) {
        const auto* desc{dynamic_cast<const DescriptorScriptPubKeyMan*>(spkm)};
        if (!desc) continue;
        CKey key;
        if (const auto provider{desc->GetSigningProvider(pubkey)}; provider && provider->GetKey(pubkey.GetID(), key)) return key;
    }
    return std::nullopt;
}

std::optional<CKey> GetPrivateKey(const CWallet& wallet, const XOnlyPubKey& xonly)
{
    AssertLockHeld(wallet.cs_wallet);
    for (const CPubKey& pubkey : xonly.GetCPubKeys()) {
        if (auto key{GetPrivateKey(wallet, pubkey)}) return key;
    }
    return std::nullopt;
}

} // namespace wallet
