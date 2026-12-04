# DeepOnion 2 consensus specification

This is the consensus specification of DeepOnion 2: the rules a node enforces beyond Bitcoin Core
v32.1. It turns the decisions in `doc/deeponion-porting-plan.md` (section 2, decisions 1 to 8, and
section 4) into exact rules. Phases 2 to 5 of the plan implement it.

Every section is implemented on this branch, with tests.

Amounts are in satoshis (1 ONION = 10^8 sat). `H(x)` is SHA256d. `||` is byte concatenation in
Bitcoin's serialization format (little-endian integers, `uint256` as 32 bytes).

## 1. Everything not listed here is Bitcoin's

Transactions, scripts, txids, sighashes, segwit, taproot, the UTXO set, mempool policy, P2P
messages and BIP152 compact blocks follow Bitcoin Core v32.1, with these differences:
- The network identity of section 2 of the porting plan (implemented in Phase 1).
- No fork points: every rule applies from the first block (section 3 of the plan; implemented).
- BIP94 (timewarp) applies on every network (implemented).
- Transactions have no `nTime` field (decision 1). Times come from block headers.
- Tapscript has one more opcode, `OP_COINSTAKEVERIFY`, for cold staking (section 3.8).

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

Whether a block is PoS is read from `nVersion`. Both fields are set when the block is connected
(`ConnectBlock`), and shown by `getblockheader` / `getblock` as `stakemodifier` and
`prevoutstake`, with `proofofstake`.

### 2.6 Headers

A PoS header carries no proof of work: `CheckHeaderProof` accepts it whatever its hash, and its
proof (kernel and signature) is checked with the block (section 3). Its `nBits` must still be the
PoS target of section 3.7 (`bad-diffbits`).

## 3. Proof of stake (implemented in Phase 3)

Code: `src/pos/` (`difficulty`, `kernel`, `reward`, `stake`, `sign`, `header`), called from
`validation.cpp`, `pow.cpp` and `coins.cpp`. Tests: `src/test/deeponion_pos_tests.cpp` and
`test/functional/deeponion_pos.py`; `test/functional/test_framework/pos.py` builds PoS blocks.

### 3.1 Phases of the chain

| Heights | Valid blocks |
|---|---|
| 1 to `pow_last_height` (mainnet 20,160) | PoW. PoS as well, once coins have reached the minimum stake depth (overlap). |
| above `pow_last_height` | PoS only (`bad-pow-height`). |

Per-network values are in `Consensus::Params::pos` (`src/pos/params.h`).

Regtest keeps Bitcoin's PoW schedule so upstream tests run unchanged: 50 coins halving every 150
blocks, `pow_last_height` 1,000,000, a PoS reward of 1 coin, `stake_min_depth` 2, a PoS target
fixed at its limit, no reorg limit and a 2 hour future limit. The debug options
`-powlastheight`, `-maxreorgdepth` and `-maxfutureblocktime` override these on regtest.

### 3.2 Stake modifier (modifier v2)

```
modifier(genesis) = 0
modifier(b) = H(modifier(prev(b)) || x(b))
```

- PoS block: `x(b)` = the kernel prevout's txid. It does not depend on the block's time, so a
  staker cannot grind the modifier.
- PoW block: `x(b)` = the block ID, which gives the modifier entropy during the PoW phase.

### 3.3 Kernel

A PoS block at height `h` with time `t`, whose kernel input (`vtx[1].vin[0]`) spends output
`prevout` of value `v`, confirmed in block `c` at height `h_c`:

```
kernel = H(modifier(prev) || prevout.hash || prevout.n || t)
valid if  UintToArith256(kernel) / v <= target(nBits)        (integer division)
```

- The kernel input is unspent (`bad-cs-kernel-missing`).
- `v >= min_stake_amount` (mainnet 1 ONION; `bad-cs-kernel-amount`).
- `h - h_c >= stake_min_depth` (mainnet 1,440, regtest 2; `bad-cs-kernel-depth`).
- The kernel meets the target (`bad-cs-kernel`). The target must not exceed `pos_limit`.
- `t % stake_timestamp_granularity == 0` (mainnet 16 s, regtest 1 s; `bad-pos-time-mask`).
- `t > median time past` (Bitcoin's rule) and `t <= now + max_future_block_time` (mainnet 120 s,
  for PoW and PoS blocks; `time-too-new`).
- There is no coin age and no maximum age.

The kernel is checked in `ConnectBlock`, and also before the block is stored when it extends the
active tip (`AcceptBlock`), so a peer cannot fill the disk with unstaked blocks on the tip.

Dividing the hash by the amount (instead of multiplying the target) avoids overflow and is the
exact rule.

### 3.4 Coinstake

- Shape (`CTransaction::IsCoinStake`): at least one input, the first not null; at least two
  outputs; `vout[0]` is empty (value 0, empty script), which marks it as a coinstake.
- It is `vtx[1]` of a PoS block, exactly one per block, and nowhere else, in PoS or PoW blocks
  (`bad-cs-missing`, `bad-cs-position`). Never accepted into the mempool (`coinstake`).
- Every input spends an output with the kernel input's script (`bad-cs-input-script`), and every
  output after `vout[0]` pays that script (`bad-cs-output-script`), as cold staking requires.
- The kernel script is P2PK, P2PKH, P2WPKH or P2TR (`bad-cs-script-type`); a P2TR kernel must
  be a cold-staking output spent through its cold-staking leaf (section 3.8).
- Its outputs mature like coinbase outputs (`maturity`, mainnet 100 blocks): the UTXO set flags
  them as coinbase. The empty `vout[0]` is not added to the UTXO set.
- The coinbase of a PoS block pays 0 in every output (`bad-cb-pos-value`) and carries the witness
  commitment.
- Reward: the coinbase (PoW) or the coinstake (PoS, its outputs minus its inputs) may claim at
  most `reward(h) + fees` (section 3.6; `bad-cb-amount`, `bad-cs-amount`).

### 3.5 Block signature

- `vchBlockSig` is a 65-byte compact recoverable ECDSA signature (as `signmessage`) over the
  block ID. The node recovers the public key from it.
- The recovered key must be the one `vtx[1].vout[1]` pays to: the key itself for P2PK, its
  hash for P2PKH and P2WPKH (uncompressed keys only with P2PK and P2PKH). For P2TR it is the
  staker key of the cold-staking leaf that the kernel input (`vtx[1].vin[0]`) spends through
  (section 3.8), compared as an x-only key. Master accepts only P2PK.
- A bad signature is `bad-blk-signature` with the result `BLOCK_MUTATED`: the block ID does not
  commit to the signature, so, like a malleated witness, it does not mark the block invalid. A
  peer relaying it in a block message is disconnected; after a compact block the node fetches
  the full block.
- PoW blocks have no signature (the field is absent, see 2.2).

### 3.6 Rewards

As in section 4, item 10 of the plan:
- PoW, `h <= pow_last_height`: `Rw = floor(5M ONION / pow_last_height)`.
- PoS: `R0 >> ((h - pow_last_height - 1) / H)` with `H = pos_halving_interval`. During the
  overlap a PoS block earns `R0`.
- `MAX_MONEY` = 25M ONION. A unit test sums the maximum reward at every height and checks the cap.

### 3.7 Difficulty

PoW and PoS targets are retargeted separately (`src/pos/difficulty.cpp`).

- PoS, per block (Peercoin's, as on master):
  `target = prev_target * ((N - 1) * T + 2 * actual) / ((N + 1) * T)`, where `prev_target` and
  `actual` (the time between them) come from the last two PoS blocks, `T` is
  `pos_target_spacing` (60 s) and `N` is `pos_retarget_window` (20). `actual` is at most
  `N * T` (a negative value counts as `T`), and the result at most `pos_limit`
  (mainnet `00000000ffff...`). The first two PoS blocks use `pos_limit`.
- PoW: Bitcoin's retarget every 2016 blocks with BIP94, at a 60 s spacing
  (`nPowTargetTimespan` 2016 minutes). Between retargets a PoW block takes the `nBits` of the
  last PoW block, and the retarget starts from the last PoW block at or before the window's
  first block, so PoS blocks never set the PoW target. Regtest keeps Bitcoin's code
  (`fPowNoRetargeting`).
- Regtest: `pos_no_retargeting` keeps the PoS target at its limit (`0x207fffff`).

### 3.8 Cold staking

The owner of the coins and the staker hold different keys. The owner can spend the coins at any
time; the staker can only stake them, and the stake and its reward stay with the owner.

- **`OP_COINSTAKEVERIFY`** (`0xbb`, `OP_SUCCESS187` in Bitcoin), in tapscript only: the script
  fails (`SCRIPT_ERR_COINSTAKEVERIFY`) unless the spending transaction is a coinstake (section
  3.4: an empty first output). It takes nothing from the stack. In legacy and witness v0 scripts
  it is a bad opcode, as before. A coinstake is only valid as the second transaction of a PoS
  block, so a script passing this opcode is spent in a block that the coinstake rules bind.
- **Cold-staking output**: a P2TR output whose internal key is the owner's and whose script tree
  has a tapscript leaf (version `0xc0`, at any depth)

  ```
  OP_COINSTAKEVERIFY <32-byte x-only staker key> OP_CHECKSIG
  ```

  Descriptor: `tr(OWNER,stake(STAKER))` (`stake()` is valid only inside `tr()`).
- **Owner**: spends through the key path, in any transaction. Moving the coins ends the
  delegation.
- **Staker**: the leaf is only valid in a coinstake, and the coinstake rules (3.4) make every
  input spend the kernel's script and every output pay it back, so the staker cannot move the
  coins. It signs the leaf (Schnorr) and the block (3.5) with the staker key.
- A P2TR kernel spent through its key path, or through another leaf, cannot sign a block
  (`bad-blk-signature`): a P2TR output can be staked only through a cold-staking leaf. An
  owner who stakes their own coins uses a P2PK, P2PKH or P2WPKH output, or delegates to a key of
  their own.
- What a staker can still do: lock the owner's coins for the coinstake maturity (100 blocks) each
  time it stakes them, split or combine them (always at the owner's script) and choose the
  block's transactions. It gets no reward; that is between owner and staker.

### 3.9 Reorgs, headers and Fake Stake defences

- Maximum reorg depth: `max_reorg_depth` (mainnet 500; 0 disables it, as on regtest). A header
  whose fork point is deeper than that below the active tip is invalid (`bad-fork-too-deep`).
- A PoS block's signature is checked whenever its block is (`CheckBlock`).

PoS headers and blocks cost nothing to make, so a node does not store or keep what it cannot
check (Fake Stake). These are node policy, not consensus:

- **Kernel before storing** (`ChainstateManager::PreCheckProofOfStake`). A PoS block's kernel is
  checked before the block is written to disk whenever the answer is certain: its parent is the
  active tip, or its kernel coin is unspent at the tip and no newer than the fork point (its value
  and height are then the same on the block's own chain). A failure marks the block invalid.
- **Unknown kernels.** When the kernel cannot be checked yet (its coin was spent on the active
  chain after the fork, created on the block's own chain, or never existed), the block is stored
  only if the node requested it (it lies on the best header chain); it is checked when connected.
- **Stake modifier when stored.** Each block's modifier is computed when the block is stored, if
  its parent's is known, so side chains have theirs (`ConnectBlock` sets it too).
- **Duplicate stakes.** The node remembers the stake (kernel prevout, block time) of the last
  100,000 stored PoS blocks. An unrequested block reusing a stake seen in another block is not
  stored; nothing is marked invalid, so the node can still fetch it when a peer announces it.
- **PoS headers off the active chain.** Each peer has a budget of 1,000 new PoS headers that fork
  off the active chain below its tip, refilled by one per PoS target spacing; a peer that exceeds
  it is disconnected. Headers extending the tip are bounded by the future-time limit (a synced
  node accepts only a few dozen) and, during initial sync, by minimum chain work.
- **Headers presync** (`HeadersSyncState`, used while a peer's chain is below minimum chain work)
  checks PoW headers against the last PoW header and PoS headers against the last PoS header,
  within the bounds of the per-block retarget (`pos::DifficultyTransitionChecker`).

Not covered: a PoS header's chainwork comes from its `nBits`, which needs no kernel. Within the
retarget bounds and timestamp rules, a forged header chain can claim more work than the real
one; the node then downloads it, finds the first invalid kernel and disconnects the peer. The
per-peer budget bounds the cost.
