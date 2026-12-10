// Copyright (c) 2026 The DeepOnion developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_POS_STAKE_H
#define BITCOIN_POS_STAKE_H

#include <consensus/amount.h>
#include <pubkey.h>

#include <optional>

class BlockValidationState;
class CBlock;
class CBlockIndex;
class CCoinsViewCache;
class CScript;
class CTransaction;
class CTxIn;
class TxValidationState;
namespace Consensus {
struct Params;
} // namespace Consensus

/** DeepOnion: proof-of-stake block rules (doc/deeponion-consensus-spec.md, sections 3.3 to 3.6). */
namespace pos {

/** The key that signs a PoS block, as the kernel input (vtx[1].vin[0]) reveals
 *  it (spec 3.5). Read from the input alone, so the block signature can be
 *  checked without the UTXO set; CheckCoinStake then checks it against the
 *  kernel's script. */
struct KernelSigner {
    enum class Type {
        PKH,     //!< P2PKH: scriptSig <sig> <pubkey>
        WPKH,    //!< P2WPKH: witness <sig> <pubkey>
        COLD,    //!< P2TR through a cold-staking leaf (spec 3.8): its staker key
        UPGRADE, //!< P2TR through a leaf of an unknown version: reserved (spec 3.10)
    };
    Type type;
    CPubKey pubkey; //!< PKH, WPKH
    XOnlyPubKey xonly; //!< COLD
};

std::optional<KernelSigner> GetKernelSigner(const CTxIn& kernel_in);

/** Context-free rules: coinstake position, zero-value coinbase in PoS blocks
 *  and (if check_signature) the block signature. */
bool CheckBlock(const CBlock& block, BlockValidationState& state, bool check_signature);

/** Block signature: a 65-byte compact signature of the block hash by the
 *  kernel input's signer (GetKernelSigner). Not checked for a kernel spent
 *  through a leaf of an unknown version, which a soft fork may give a new
 *  signature scheme (spec 3.10). */
bool CheckBlockSignature(const CBlock& block);

/** Whether script is one a PoS block can be signed for: P2PKH, P2WPKH or
 *  P2TR (cold staking). */
bool IsStakeScript(const CScript& script);

/** Kernel rules against the UTXO set before the block: the kernel input
 *  exists, is deep and large enough, and its kernel hash meets the target. */
bool CheckProofOfStake(const CBlock& block, const CBlockIndex* pindexPrev, const CCoinsViewCache& view,
                       const Consensus::Params& params, BlockValidationState& state);

/** Coinstake inputs and outputs at nHeight (in place of Consensus::CheckTxInputs,
 *  as the coinstake's outputs exceed its inputs): every input is available and
 *  mature and spends the kernel's script, the kernel input's signer belongs to
 *  that script, and for a cold-staking kernel every output after the empty
 *  marker pays that script. value_in is set to the total input value. */
bool CheckCoinStake(const CTransaction& tx, TxValidationState& state, const CCoinsViewCache& view, int nHeight, CAmount& value_in);

} // namespace pos

#endif // BITCOIN_POS_STAKE_H
