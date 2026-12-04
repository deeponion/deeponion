# DeepOnion 2 consensus specification

This is the consensus specification of DeepOnion 2: the rules a node enforces beyond Bitcoin Core
v32.1. It turns the decisions in `doc/deeponion-porting-plan.md` (section 2, decisions 1 to 8, and
section 4) into exact rules. Phases 2 to 4 of the plan implement it.

Status of each section:
- **Implemented**: in the code on this branch, with tests.
- **Decided**: settled in the porting plan, not implemented yet.
- **Proposed**: a detail the plan leaves open. Review before the phase that implements it.

Amounts are in satoshis (1 ONION = 10^8 sat). `H(x)` is SHA256d. `||` is byte concatenation in
Bitcoin's serialization format (little-endian integers, `uint256` as 32 bytes).

## 1. Everything not listed here is Bitcoin's

Transactions, scripts, txids, sighashes, segwit, taproot, the UTXO set, mempool policy, P2P
messages and BIP152 compact blocks follow Bitcoin Core v32.1, with these differences:
- The network identity of section 2 of the porting plan (implemented in Phase 1).
- No fork points: every rule applies from the first block (section 3 of the plan; implemented).
- BIP94 (timewarp) applies on every network (implemented).
- Transactions have no `nTime` field (decision 1). Times come from block headers.

## 2. Block format (implemented in Phase 2)

### 2.1 Header

The header is Bitcoin's 80-byte header, unchanged in layout:
`nVersion, hashPrevBlock, hashMerkleRoot, nTime, nBits, nNonce`.

- **Block ID**: `H(header)`, as in Bitcoin. It is what `hashPrevBlock`, inventories, the block
  index and RPCs use.
- **PoS marker**: bit 30 of `nVersion` (`0x40000000`, `BLOCK_VERSION_POS_BIT`). A header with the
  bit set is a proof-of-stake header; without it, a proof-of-work header. The bit is outside
  BIP9's deployment bits (0 to 28) and is masked out before version-bits processing (section 2.4).
  A PoS header's `nNonce` has no meaning (stakers set it to 0).
- **PoW hash**: `GetPoWHash(header)`, a separate function from the block ID (decision 3). For now
  it is `H(header)`. A PoW header is valid if `GetPoWHash(header) <= target(nBits)` and
  `target(nBits) <= powLimit`, as Bitcoin's `CheckProofOfWork`. A PoS header has no hash proof.
- **Chainwork**: `GetBlockProof` from `nBits` for both kinds (decision 2). PoS headers add work
  according to their PoS target.

### 2.2 Block

```
block = header || vtx || [vchBlockSig]
```

- `vtx`: the transactions, as in Bitcoin (with or without witness depending on context).
- `vchBlockSig`: a byte vector (compact-size length, then bytes). It is serialized **only** when
  the header has the PoS bit **and** `vtx` is not empty.
  - PoW blocks serialize exactly as in Bitcoin.
  - A PoS block always has at least two transactions (coinbase and coinstake), so it always
    carries the field.
  - A header with no transactions (the `headers` message, which Bitcoin sends as blocks with a
    zero transaction count) never carries it. `headers` messages are unchanged and never carry a
    block signature.
- `vchBlockSig` is not part of the block ID or the merkle root. It counts towards the block's
  serialized size and weight (non-witness data, weight factor 4).

### 2.3 Compact blocks (BIP152)

`cmpctblock` is `header || nonce || shortids || prefilledtxn || [vchBlockSig]`. The signature is
present only when the header has the PoS bit. A node rebuilding the block from a compact block
copies it into the block. `getblocktxn` and `blocktxn` are unchanged.

### 2.4 Version bits

Version-bits signalling (BIP9) and the unknown-version warnings see `nVersion` with the PoS bit
cleared, so PoS blocks signal deployments like PoW blocks. The block template never sets the PoS
bit for a PoW block.

### 2.5 Block index

Each block index entry (`CBlockIndex`, stored as `CDiskBlockIndex`) carries, after Bitcoin's
fields:

| Field | Type | Stored for | Meaning |
|---|---|---|---|
| `nStakeModifier` | `uint256` | every block | stake modifier after this block (section 3.2) |
| `prevoutStake` | `COutPoint` | PoS blocks | the kernel input (`vtx[1].vin[0].prevout`) |

Whether a block is PoS is read from `nVersion`. Phase 3 sets these fields when a block is
accepted; until then they are null.

### 2.6 Phase 2 behaviour

Until the PoS rules of Phase 3 exist, a header with the PoS bit is invalid: block and header
validation reject it with `bad-pos-not-enabled`, and peers sending one are treated like peers
sending a header with invalid proof of work.

## 3. Proof of stake (Phase 3)

### 3.1 Phases of the chain (decided)

| Heights | Valid blocks |
|---|---|
| 1 to `pow_last_height` (mainnet 20,160) | PoW. PoS as well, once coins have reached the minimum stake depth (overlap). |
| above `pow_last_height` | PoS only. |

Per-network values are in `Consensus::Params::pos` (`src/pos/params.h`).

### 3.2 Stake modifier (decided: modifier v2)

```
modifier(genesis) = 0
modifier(b) = H(modifier(prev(b)) || x(b))
```

- PoS block: `x(b)` = the kernel prevout's txid (decided).
- PoW block: `x(b)` = the block ID (**proposed**: gives the modifier entropy during the PoW phase
  instead of leaving it at 0).

### 3.3 Kernel (decided: amount weighting, 16 s mask; formula proposed)

A PoS block at height `h` with time `t`, whose kernel input (`vtx[1].vin[0]`) spends output
`prevout` of value `v`, confirmed in block `c` at height `h_c`:

```
kernel = H(modifier(prev) || prevout.hash || prevout.n || t)
valid if  UintToArith256(kernel) / v <= target(nBits)        (integer division)
```

- `v >= min_stake_amount` (mainnet 1 ONION).
- `h - h_c >= stake_min_depth` (mainnet 1,440).
- `t % stake_timestamp_granularity == 0` (mainnet 16 s, regtest 1 s).
- `t > median time past` (Bitcoin's rule) and `t <= now + max_future_block_time` (mainnet 120 s).
- There is no coin age and no maximum age.

Dividing the hash by the amount (instead of multiplying the target) avoids overflow and is the
exact rule.

### 3.4 Coinstake (decided)

- `vtx[1]` of a PoS block, exactly one per block. Never accepted into the mempool.
- Shape: at least one input; at least two outputs; `vout[0]` is empty (value 0, empty script),
  which marks it as a coinstake.
- It pays the staked value back to the kernel input's own script (required for cold staking).
- Its outputs mature like coinbase outputs (`maturity`, mainnet 100 blocks).
- The coinbase of a PoS block pays 0 in every output and carries the witness commitment.
- Reward: the coinbase (PoW) or the coinstake (PoS) may claim at most `reward(h) + fees`
  (section 3.6).

### 3.5 Block signature (decided)

- `vchBlockSig` is an ECDSA signature over the block ID, low-S and strict DER.
- The key is the one the coinstake's kernel output pays to (decided); for a cold-staking output
  (section 3.8) the staker key.
- Output types the key is taken from (**proposed**): P2PK, P2PKH and P2WPKH, plus the cold-staking
  output. Master accepts only P2PK.
- PoW blocks have no signature (the field is absent, see 2.2).

### 3.6 Rewards (decided)

As in section 4, item 10 of the plan:
- PoW, `h <= pow_last_height`: `Rw = floor(5M ONION / pow_last_height)`.
- PoS: `R0 >> ((h - pow_last_height - 1) / H)` with `H = pos_halving_interval`. During the
  overlap a PoS block earns `R0`.
- `MAX_MONEY` = 25M ONION. A unit test sums the maximum reward at every height and checks the cap.

### 3.7 Difficulty (proposed)

- PoW and PoS targets are retargeted separately, each from the previous block of the same kind.
- Proposed formula, per block (Peercoin's, as on master):
  `target = prev_target * ((N - 1) * T + 2 * actual) / ((N + 1) * T)`, where `T` is the target
  spacing of the kind, `actual` is the time between the last two blocks of that kind and `N` is
  the averaging window in blocks. Bounded by `powLimit` (PoW) and a PoS limit.
- Regtest: `pos_no_retargeting` keeps the PoS target at its limit.
- BIP94 and the 120 s future limit are checked against both kinds.

### 3.8 Cold staking (decided: taproot script path; details in Phase 4)

The owner spends through the taproot key path. A script leaf holding the staker key may only be
spent in a coinstake that pays the same output script back. The exact leaf script is specified
with Phase 4.

### 3.9 Reorgs and headers (decided)

- Maximum reorg depth: 500 blocks (mainnet). Deeper reorgs are refused.
- PoS headers are accepted only near the active tip or from peers that have delivered valid
  blocks. Kernel and block signature are checked before a PoS block is stored. Unconnected
  headers and blocks per peer are limited.
