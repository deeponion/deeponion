# DeepOnion 2 on Bitcoin Core 32: porting plan

This branch (`deeponion-2-bitcoin32`) starts from unmodified Bitcoin Core v32.1. The goal is
DeepOnion 2: a new chain with its own genesis block that adds DeepOnion's hybrid proof-of-work /
proof-of-stake consensus to the modern Bitcoin codebase.

The new chain has no obligation to the existing DeepOnion chain (`master`, v2.3.4 on Bitcoin 0.16):
- no syncing of old blocks
- no peer compatibility
- no wallet migration

`master` is a reference implementation of the PoS design, not a format to stay compatible with.
Where master made a choice only for historical reasons, this plan says so and recommends whether
to keep it.

References in this document:
- `master:<path>` means the file on the `master` branch.
- `deeponion-2.0` is an earlier, abandoned attempt on Bitcoin 23. It only copied `pos.cpp` in.
- `segwit_pos` holds the PoS witness-commitment fixes, merged into `master`.

## 1. What master's PoS consists of

| Area | On master (`master:<file>`) |
|---|---|
| PoS kernel | `src/pos.cpp`: stake modifier (`ComputeNextStakeModifier`, `MODIFIER_INTERVAL_RATIO`), kernel hash (`CheckStakeKernelHash`), `CheckProofOfStake`, `CheckCoinStakeTimestamp`, stake-modifier checksum checkpoints. |
| Block structure | A PoS block's `vtx[0]` is an empty coinbase and `vtx[1]` is the coinstake. `CBlock::vchBlockSig` (after `vtx`) is signed by the staking key. `CheckBlockSignature` is in `src/validation.cpp`. |
| Block index | `CBlockIndex` gains `nFlags` (PoS, stake entropy bit, generated-modifier), `nStakeModifier`, `prevoutStake`, `nStakeTime` and `hashProofOfStake`, all persisted in `CDiskBlockIndex`. |
| Difficulty | Separate PoW and PoS retargeting every block: `GetLastBlockIndex(pindex, fProofOfStake)` and `GetNextWorkRequired(..., fProofOfStake)` in `src/pow.cpp`. PoW spacing 240 s, PoS spacing 60 s. |
| Rewards | `GetProofOfWorkReward` and `GetProofOfStakeReward` in `src/validation.cpp`. PoS reward is coin-age based (10% / 5% / 1% per year); `GetCoinAge`. |
| Params | `nStakeMinAge` 1 d, `nStakeMaxAge` 30 d, `nModifierInterval` 480 s, `nCoinbaseMaturity` 40, `nPosTargetSpacing` 60 s. |
| Tx timestamp | `CTransaction::nTime`, serialized after `nVersion` and included in legacy sighash (Peercoin-style). It is used for coin age and the coinstake timestamp. |
| PoW hash | X13 (`HashX13`, 13 `sph_*` implementations in `src/crypto/`). |
| Staking | `CWallet::CreateCoinStake`, `GetStakeWeight`, stake balances in `src/wallet/wallet.cpp`. Staking thread (`Stake`, `CheckStake`) and block signing in `src/miner.cpp`. |
| Tor | Tor compiled in and run in-process (`src/torservice.cpp`), Tor-only P2P, obfs4/meek transports. |
| Extras | Stealth addresses (`stealth.cpp`), secure messaging (`smessage.cpp`), DeepSend (`rpc/deepsend.cpp`), Qt themes. |

## 2. Design decisions a new chain opens up

Each item has a recommendation. All of them are the project's call.

1. **Transaction `nTime`: dropped (decided).** Bitcoin's transaction format, txid/sighash, PSBT,
   mempool and wallet stay unchanged. Stake depth and timing use the block time of the input's
   confirming block, from `CBlockIndex` (Peercoin did the same in v0.12).
2. **PoS header marker: version bit plus `nBits` chainwork (decided).** Replaces master's
   guess from the hash (`CBlockHeader::IsProofOfStake()`: "does the hash start with `00000`").
   - A reserved `nVersion` bit marks PoS headers. It is outside the BIP9 range used for deployments.
   - Chainwork comes from `nBits` for both PoW and PoS headers (`GetBlockProof`), so PoS headers add
     work even though they carry no hash proof.
   - PoS headers are accepted only near the active tip, or from peers that have delivered valid
     blocks. Bitcoin 32's headers presync and minimum-work checks are adapted for this (section 4,
     item 4).
3. **PoW hash: SHA256d for now (decided, revisitable until mainnet).** Development and testnets
   use SHA256d. Because PoW only runs during the 14-day launch phase (item 4), the algorithm
   decides who receives the launch distribution. With SHA256d, Bitcoin ASIC owners could take most
   of it. Alternatives: RandomX (CPU-oriented, fairest) and X13 (master's, has ASICs).

   To keep the choice open, the block ID stays `CBlockHeader::GetHash()` (SHA256d) and the PoW check
   calls a separate `GetPoWHash()` hook in `src/pos/`. Switching later changes that one function
   plus the chain params' genesis/`powLimit`. The final choice must be made before mainnet genesis;
   after that, changing it is a hard fork (though it would affect only the launch blocks).
4. **Launch: 14-day PoW phase minting 5M, then PoS (decided).** See section 4, items 8 and 10.
5. **Soft forks: all active from the first block.** Required. See section 3 for the full list of
   fork points to remove.
6. **Segwit commitment in the coinbase (decided).** As in Bitcoin, for both PoW and PoS blocks. In a
   PoS block the coinbase (`vtx[0]`) pays 0 and carries only the witness commitment. The coinstake
   (`vtx[1]`) is covered like any other transaction. Port the PoS merkle/commitment fixes from
   `segwit_pos`.
7. **Tor: embedded or external (deferred, see below).** Bitcoin 32 already supports onion networking with an external Tor
   (`-proxy`, `-onlynet=onion`, `-listenonion` with the control port). Embedding Tor, as master does,
   means maintaining a Tor build inside CMake again.
8. **Extras: dropped (decided).** Stealth addresses, secure messaging and DeepSend are not ported.
   No code from `master:src/stealth.cpp`, `src/smessage.cpp` or `src/rpc/deepsend.cpp` comes across,
   and no related RPCs, P2P messages or GUI pages are added.

### Network identity (decided)

| | Mainnet | Testnet (testnet3) | Testnet4 | Signet | Regtest |
|---|---|---|---|---|---|
| Ticker | ONION2 | | | | |
| Message start (magic) | `4F 4E 49 4F` ("ONIO") | `4F 4E 49 54` ("ONIT") | `4F 4E 49 34` ("ONI4") | derived from the signet challenge, as in Bitcoin | `4F 4E 49 52` ("ONIR") |
| P2P port | 27776 | 31903 | 21831 | 32189 | 30880 |
| Onion target port (P2P + 1) | 27777 | 31904 | 21832 | 32190 | 30881 |
| RPC port | 32027 | 27613 | 25457 | 28459 | 21879 |
| Bech32 HRP | `on` | `to` | `to` | `to` | `onrt` |
| Base58 P2PKH prefix | 90 (`0x5a`): addresses start with `d` | 127: `t` | 127: `t` | 127: `t` | 127: `t` |
| Base58 P2SH prefix | 63: `S` | 125: `s` | 125: `s` | 125: `s` | 125: `s` |
| WIF secret key prefix | 218 (P2PKH + 128): `Z` (compressed) | 255: `e` | 255: `e` | 255: `e` | 255: `e` |
| BIP32 extended keys | Bitcoin's `xpub`/`xprv` | `tpub`/`tprv` | `tpub`/`tprv` | `tpub`/`tprv` | `tpub`/`tprv` |
| Data directory | Linux `~/.DOnion`, Windows `%LOCALAPPDATA%\DOnion`, macOS `~/Library/Application Support/DOnion`. Test networks use subdirectories, as in Bitcoin. | | | | |
| Config file | `DOnion.conf` | | | | |

Notes:
- Version byte 90 is the only one for which every 25-byte base58 address starts with `d`. Master's
  31 gave `D`, so old and new addresses look different.
- Testnet3, testnet4 and signet share base58 prefixes and HRP, as they do in Bitcoin. The
  extended-key prefixes are kept as Bitcoin's for compatibility with wallets, hardware wallets and
  descriptors.
- Ports were picked at random in 20000-32767. That range avoids the Linux ephemeral range, Bitcoin's
  ports, master's 17570/18580, Tor's 9050/9051/9150 and `/etc/services` entries.
- The mainnet magic is printable ASCII. Bitcoin picks non-ASCII bytes so the magic is unlikely to
  appear in other data when a node looks for message boundaries. ASCII magic works but is slightly
  more likely to show up in other data. Kept as chosen.
- Signet: the code is kept, but there is no DeepOnion default signet (decided). The project runs no
  signer and publishes no signet seeds. Anyone can start a private signet with
  `-signetchallenge=<script>`.
  - Bitcoin falls back to its own default signet challenge and seeds when `-signetchallenge` is not
    given. Remove that default, so that `-signet` without `-signetchallenge` fails at startup with a
    clear error.
  - Signet's block-signature check (`CheckSignetBlockSolution`, in the coinbase) must work together
    with PoS blocks (coinstake and block signature). That is part of Phase 3, and
    `feature_signet.py` must keep passing.
  - The column above gives the parameters every custom signet uses.
- Each network needs a newly mined genesis block (Phase 1).

### Still open

- **Tor (decision 7): deferred.** No embedded Tor for now. Bitcoin 32's existing support for an
  external Tor (`-proxy`, `-onlynet=onion`, `-listenonion`) stays as it is. Revisit after Phase 4.
- **Block time and block weight (section 4, item 12).** To be measured on the test network over Tor
  before mainnet.
- **Final PoW hash (decision 3).** SHA256d for now; must be final before mainnet genesis.

## 3. Removing Bitcoin's fork points

Bitcoin activated its consensus changes at specific heights or via version-bits signalling, and
still carries per-network exceptions for historic blocks. DeepOnion 2 has no history, so every
current rule must apply from the first block, with no activation logic left. In Bitcoin 32 the
fork points are:

| Fork point | Where | Action |
|---|---|---|
| Buried heights: `BIP34Height` (+ `BIP34Hash`), `BIP65Height`, `BIP66Height`, `CSVHeight`, `SegwitHeight` | `Consensus::Params` (`src/consensus/params.h`), set per network in `src/kernel/chainparams.cpp`. Checked through `DeploymentActiveAt` / `DeploymentActiveAfter` (`src/deploymentstatus.h`) using `Consensus::BuriedDeployment`. | Set to 0 for segwit and 1 for the rest (the genesis coinbase is never validated, so 1 is the first block a rule can apply to). This is what regtest already does. Then remove the fields and make `DeploymentActive*` for buried deployments return `true`. Or remove the checks and enforce the rules unconditionally. |
| BIP16 and Taproot exceptions | `consensus.script_flag_exceptions` (mainnet/testnet chainparams), consumed in `GetBlockScriptFlags` (`src/validation.cpp`). | Leave empty for every network. Remove the mechanism so `GetBlockScriptFlags` always returns the full flag set. |
| BIP30 special cases | `IsBIP30Repeat`, `IsBIP30Unspendable`, the hardcoded heights 91722/91812/91842/91880, `BIP34_IMPLIES_BIP30_LIMIT` = 1983702, and the `BIP34Hash` shortcut in `ConnectBlock` (`src/validation.cpp`). | Delete. With BIP34 active from block 1, coinbases are unique, so the special cases and the height-based skipping of the BIP30 check are not needed. Keep or drop the BIP30 check itself on purpose, and document the choice. |
| Version-bits deployments | `Consensus::DeploymentPos` (only `DEPLOYMENT_TESTDUMMY` remains), `vDeployments`, `MinBIP9WarningHeight`, `VersionBitsDeploymentInfo` (`src/deploymentinfo.cpp`), `-vbparams`. | Keep the BIP9 machinery for DeepOnion's own future forks, with no deployments at launch except `TESTDUMMY` (needed by the version-bits tests). Set `MinBIP9WarningHeight` to 0. |
| Test-only activation overrides | `-testactivationheight=name@height` (`src/chainparams.cpp`), used by functional tests that check pre-activation behaviour. | Remove along with the buried heights. Delete or rewrite the functional tests that check behaviour before activation (for example `feature_cltv.py`, `feature_dersig.py`, `feature_csv_activation.py`, `feature_segwit.py` pre-activation parts, `feature_bip68_sequence.py` activation checks). |
| Chain-specific trust anchors | `nMinimumChainWork`, `defaultAssumeValid`, `m_assume_utxo_data`, `chainTxData`, checkpoints. | Empty or zero at launch. Fill in after the chain has history. |
| Network-specific rules | `fPowAllowMinDifficultyBlocks` and `enforce_BIP94` (testnet timewarp rule). | `enforce_BIP94` on for every network (decided). `fPowAllowMinDifficultyBlocks` only on regtest. |

Done when no consensus code path depends on block height except the reward schedule, the
coinbase maturity and DeepOnion's PoS rules. `git grep -n 'Height' src/consensus src/kernel/chainparams.cpp src/validation.cpp`
must show only those.

## 4. Proof-of-stake improvements a new chain allows

Master's PoS is the 2012-era Peercoin/NovaCoin design ("PoS v1/v2"), with coin age and
stake modifier v1. A new genesis is the only cheap moment to adopt what PoS chains learned since.
Each item has a recommendation; together they would form the DeepOnion 2 consensus spec.

### Kernel and stake modifier

1. **Weight by amount, not coin age (decided).** Coin age lets coins sit offline and accumulate
   weight, then stake in bursts. That rewards staking only now and then, and makes attacks with
   dormant coins cheaper. The kernel's weight is the UTXO amount, and an output can stake once it
   has reached the minimum stake depth (item 11). There is no maximum age. `GetCoinAge` goes away.
2. **Stake modifier v2 (decided).** Replace master's `ComputeNextStakeModifier`. It selects blocks
   across timed intervals using `MODIFIER_INTERVAL_RATIO`, entropy bits and modifier checksums.
   Use instead `modifier = hash(prev_modifier, kernel_prevout_hash)` per block. Simpler,
   deterministic, and it needs no stake-modifier checkpoints.
3. **Timestamp mask of 16 s (decided).** PoS block timestamps must be a multiple of 16 s. Each UTXO
   then gets one kernel attempt per 16 s instead of one per second, which cuts grinding and
   staking CPU use.

### Security

4. **"Fake Stake" resource-exhaustion defences (required).** In 2019 the "Fake Stake" disclosure
   showed that many PoS chains wrote unvalidated PoS blocks and headers to disk and memory,
   letting attackers with no stake fill them up. Bitcoin 32's defence (headers presync, minimum
   chain work) is based on proof-of-work and does not apply to PoS headers. Required:
   - check the kernel and block signature before storing a block;
   - accept PoS headers only near our active tip, or only from peers that have delivered valid blocks;
   - limit unconnected headers and blocks per peer, and disconnect peers who send invalid stake.

   This drives decision 2 and has to be designed together with headers sync.
5. **Long-range attack protection (required).** Old keys cost nothing to reuse, so an attacker who
   gets hold of keys that once held stake can build an alternative history from far back. Use:
   - a maximum reorg depth of 500 blocks (item 11): nodes refuse deeper reorgs, which gives finality after 500 blocks;
   - checkpoints and `assumevalid` updated in each release, so new nodes start from a recent trusted point.

   Master has neither.
6. **Future-timestamp limit of 120 s (decided).** Master inherited Bitcoin's `MAX_FUTURE_BLOCK_TIME`
   of 2 hours. With 60 s PoS blocks, that lets a staker try kernels up to 2 hours ahead and skew
   difficulty. DeepOnion 2 rejects blocks more than 120 s ahead of the local clock. The BIP94
   timewarp rule is enforced on all networks. Check both against PoS difficulty in Phase 3.
7. **Block signature over the header hash with the coinstake key (keep).** Require low-S and
   canonical encoding, and require that the signing key is the one the coinstake pays to. With
   cold staking (item 9) the signing key is the staker key.

### Chain design

8. **Short PoW launch phase, then pure PoS (decided).** No snapshot or premine. PoW runs for
   heights 1 to 20,160 (14 days of 60 s blocks) and mints the launch distribution `D` = 5M. From
   height 20,161, only PoS blocks are valid. This removes the hybrid PoW+PoS interplay that master
   has, and needs only one difficulty algorithm in the long run.
   - Overlap: allow PoS blocks before height 20,161 as soon as launch coins have reached the minimum
     stake depth. Staking difficulty then settles before PoW ends, and the chain cannot stall at
     the switch if few stakers are online. PoW blocks above 20,160 are invalid.
   - A PoS block during the overlap earns the PoS reward. Because the PoW reward per block is larger,
     the supply bound in item 10 still holds (the cap test covers it).
9. **Cold (delegated) staking from genesis, via a taproot script path (decided).** The staking key
   and the spending key differ:
   - The owner spends through a script leaf of their own (the internal key is unspendable, so
     a future soft fork can disable taproot key path spends; consensus spec 3.10), so the owner's
     key can stay offline or on a hardware wallet.
   - A script leaf holds the staker's key. That leaf may only be used in a coinstake, and the
     coinstake must pay the stake back to the same output script (consensus rule, item 11).
   - It builds on Bitcoin 32's existing taproot and descriptor support. It is added at genesis, so
     no soft fork is needed later.
   - The wallet supports both roles: owner (delegate to a staker) and staker (stake delegated
     outputs).
   - The block signature (item 7) is made by the staker's key.
10. **Reward model: total supply capped at 25M (decided).** `MAX_MONEY` = 25,000,000 ONION, as on
    master (`master:src/amount.h`). Exact consensus values (mainnet):

    | Parameter | Value |
    |---|---|
    | PoW phase | heights 1 to 20,160 (14 days at 60 s) |
    | PoW reward `Rw` | 24,801,587,301 sat = 248.01587301 ONION per block (`floor(5M / 20,160)`) |
    | Launch distribution `D` | `Rw x 20,160` = 4,999,999.9998816 ONION |
    | PoS base reward `R0` | 475,646,879 sat = 4.75646879 ONION per block (`floor((25M - D) / (2 x H))`) |
    | Halving interval `H` | 2,102,400 blocks (4 years of 60 s blocks) |
    | PoS reward at height `h` (h > 20,160) | `R0 >> ((h - 20,161) / H)`; halvings at 2,122,561, 4,224,961, 6,327,361, ... |
    | Maximum total supply | 24,999,999.5896416 ONION (0.41 below the cap) |
    | PoS issuance, year 1 | about 2.5M = 50% of `D` |
    | Fees | go to the block's miner/staker; they create no coins |

    - The halving clock starts at the first PoS-only height (20,161), not block 0. Otherwise the
      first 20,160 PoS rewards are never issued and supply ends about 95,896 ONION short of the cap.
    - Consensus: the coinbase (PoW) or coinstake (PoS) may claim at most `reward(height) + fees`.
      For PoS this is by amount, not coin age.
    - A unit test (like Bitcoin's `subsidy_limit_test`) sums the maximum reward at every height and
      asserts the total stays at or below `MAX_MONEY`.
    - Trade-off of a hard cap: once rewards have halved away, stakers earn only fees. A 4-year halving
      keeps meaningful rewards for well over a decade.
    - Regtest/testnet use the same formulas with their own (shorter) heights (item 14).
11. **Coinstake rules and consensus parameters (decided).** Mainnet values; regtest uses tiny ones
    (item 14) and testnet may be tuned.

    | Parameter | Mainnet |
    |---|---|
    | Minimum stake depth (kernel input) | 1,440 blocks (1 day) |
    | Coinbase and coinstake maturity | 100 blocks |
    | Maximum reorg depth | 500 blocks (~8 h) |
    | Future-time limit | 120 s |
    | Timestamp mask | 16 s |
    | Minimum stake amount | 1 ONION |
    | Segwit commitment | in the coinbase |
    | BIP94 timewarp rule | enforced on all networks |

    Consensus rules for the coinstake:
    - It is at `vtx[1]` of a PoS block, there is exactly one, and it is never accepted into the mempool.
    - Its kernel input (input 0) is at least 1 ONION and at least 1,440 blocks deep.
    - It pays the staked value back to the kernel's own output script. This is required for cold
      staking.
    - It claims at most `reward(height) + fees` (item 10).
    - The block's timestamp satisfies the 16 s mask and the 120 s future limit.

    Wallet behaviour (not consensus): keep master's split/combine and reserve-balance behaviour,
    retuned for amount-weighting.

    Master's coinstake rules (`master:src/primitives/transaction.h`, `src/validation.cpp`,
    `src/pos.cpp`, `src/coins.cpp`, `src/wallet/wallet.cpp`):

    | Rule | Master | Where |
    |---|---|---|
    | Definition | At least 1 input, first input not null, at least 2 outputs, `vout[0]` empty (marker) | `CTransaction::IsCoinStake` |
    | Position | PoS block: `vtx[1]` is the coinstake, no other coinstake in the block | `CheckBlock` |
    | Coinbase in PoS block | Every coinbase output value must be 0 | `CheckBlock` |
    | Mempool | A coinstake is never accepted as a loose transaction | `AcceptToMemoryPool` |
    | Timestamp | coinstake `nTime` == block time, and >= the kernel input's tx `nTime` | `CheckBlock`, `CheckStakeKernelHash` |
    | Kernel | Only input 0 is the kernel, checked against `nBits` weighted by coin-days (`GetWeight`: age minus `nStakeMinAge`, capped at `nStakeMaxAge` 30 d) | `CheckStakeKernelHash` |
    | Minimum age | Kernel's block time + `nStakeMinAge` (1 day) <= coinstake time | `CheckStakeKernelHash` |
    | Kernel depth | Kernel input at least `nCoinbaseMaturity` (40) blocks deep | `CheckProofOfStake` |
    | Reward | Coinstake outputs - inputs <= `GetProofOfStakeReward(coin age)`; fees are not included (burned) | `ConnectBlock` |
    | Output maturity | Coinstake outputs are flagged like coinbase: spendable after 40 blocks | `AddCoins` (`coins.cpp`) |
    | Block signature | `vtx[1]->vout[1]` must be P2PK; its key signs the block hash (`vchBlockSig`) | `CheckBlockSignature` |
    | Pays back to same script | Not enforced by consensus (wallet behaviour only) | n/a |
    | Minimum stake amount | None | n/a |
    | Wallet: input selection | Coins at least 50 blocks deep (maturity + 10), above the user's `reservebalance` | `CreateCoinStake` |
    | Wallet: split | Kernel younger than `nStakeSplitAge` (20 days of weight): output split into 2 halves | `CreateCoinStake` |
    | Wallet: combine | Adds up to 100 extra inputs from the same script while total < `nStakeCombineThreshold` (100 ONION); skips inputs >= 100 ONION | `CreateCoinStake` |
    | Wallet: size | Coinstake must be under `MAX_BLOCK_SIZE_GEN / 5` | `CreateCoinStake` |
12. **Block time and latency over Tor.** 60 s PoS blocks over Tor (seconds of latency per hop)
    raise the share of blocks that get orphaned. Measure it on the test network (localnet with
    added latency, then the public testnet) before fixing the target spacing. With 60 s blocks,
    Bitcoin's 4M block weight allows 10x Bitcoin's throughput; decide whether that is wanted or
    whether the block weight limit scales down.

### Engineering

13. **PoS code in its own files with narrow hooks (decided).** Purpose: DeepOnion can keep
    merging new Bitcoin releases and their security fixes.
    - New code lives in DeepOnion-only files:
      - `src/pos/`: kernel, stake modifier, coinstake checks, block signature, reward, PoS params.
      - `src/wallet/stake.{h,cpp}`: coinstake creation.
      - `src/node/staker.{h,cpp}`: staking thread.
      - `src/rpc/staking.cpp`: staking RPCs.
      - `test/functional/deeponion_*.py`: tests.
    - Upstream files change only at hook points, each a call into `src/pos/` marked with a
      `// DeepOnion:` comment, so `git grep "DeepOnion:"` lists every touch point when rebasing.
      Expected hooks:
      - `validation.cpp`: `CheckBlock`, `ContextualCheckBlockHeader`, `ConnectBlock`, header acceptance.
      - `pow.cpp`: difficulty dispatch.
      - `chain.h`: PoS index fields.
      - `primitives/block.h`: block signature.
      - `net_processing.cpp`: PoS header handling.
      - `kernel/chainparams.cpp`: params.
      - The wallet's interface.
    - PoS consensus parameters go in one `Consensus::Params` sub-struct (e.g. `consensus.pos`)
      rather than spread through `Consensus::Params`.
    - Internal Bitcoin names (`CBlock`, `bitcoin_node` targets, ...) stay. User-facing names change.
14. **Fast staking on regtest (decided).** Tests and `localnet.sh` must reach and stake PoS blocks
    within seconds:
    - The PoW phase ends at a low height (e.g. 100 blocks), with the same reward formulas scaled down.
    - Minimum stake depth of a few blocks, maturity of a few blocks, and minimum stake amount ~0.
    - An easiest-possible PoS target and a `fPoSNoRetargeting` flag (like regtest's
      `fPowNoRetargeting`).
    - Timestamp mask of 1 s.
    - A regtest-only RPC that stakes one block immediately from a wallet (e.g.
      `generatestake <n>`), the PoS counterpart of `generatetoaddress`, so tests don't wait on the
      staking thread.
    - Max reorg depth and future-time limit settable per test through `-` options.

## 5. Phases

Each phase ends with the branch building and Bitcoin's unit tests (`ctest`) and functional tests
(`build/test/functional/test_runner.py`) passing. Tests whose expectations change with DeepOnion
rules are updated in the same change. New PoS behaviour gets new unit tests and regtest functional
tests.

### Phase 0: baseline (done)
- Bitcoin Core v32.1 builds unmodified on Ubuntu 26.04 with CMake, including wallet, GUI, ZMQ and IPC.
- All 377 unit tests pass. The functional suite passes: 283 tests pass and 19 are skipped. The skipped ones need optional
  extras: the Python `zmq` and `pycapnp` modules, USDT tracing, or downloaded previous releases.

### Phase 1: identity and chain parameters (done)
- Rename binaries (`DeepOniond`, `DeepOnion-cli`, `DeepOnion-tx`, `DeepOnion-qt`, `DeepOnion-wallet`),
  the data dir (`DOnion`), the config file (`DOnion.conf`), the client name and the ticker (ONION2).
- Chain params for mainnet, testnet3, testnet4, signet and regtest from the network identity table
  (section 2): message start, ports, base58 prefixes, bech32 HRP, a newly mined genesis for each
  network (signet's genesis is shared by every custom signet). Remove Bitcoin's default signet
  challenge and seeds. Seeds are empty until the networks are live.
- Remove all fork points (section 3), so every rule applies from the first block. Add the PoS
  `Consensus::Params` fields.

- Done notes:
  - Binaries are renamed through `OUTPUT_NAME` only (`cmake/DeepOnionNames.cmake`); CMake target
    names, `test_bitcoin` and `bench_bitcoin` keep their upstream names.
  - Genesis blocks: timestamp message "DeepOnion 2 - a new proof-of-stake chain on Bitcoin Core 32 -
    04/Dec/2026", one 0-value `OP_RETURN` output, mined with `contrib/deeponion/mine_genesis.py`.
  - Provisional `powLimit` for mainnet/testnet3/testnet4: `000001ff...` (nBits `0x1e01ffff`). It must
    stay below 2^256 / (4 x `nPowTargetTimespan`) or `CalculateNextWorkRequired` overflows (a
    `pow_tests` sanity check caught `00000fff...`). Revisit with the PoW launch design in Phase 3.
  - No default signet: signet params without `-signetchallenge` use an inert `OP_TRUE` placeholder,
    and node startup refuses `-signet` without `-signetchallenge`.
  - `Consensus::Params::pos` (`src/pos/params.h`) holds the PoS parameters; nothing reads them yet.
    `MAX_MONEY` stays at 21M until the reward schedule lands in Phase 3.
  - Regtest PoS values: PoW phase ends at height 100. Upstream functional tests mine 200+ PoW blocks
    (the test framework's cache alone is 199), so Phase 3 must either keep PoW valid on regtest past
    that height or adapt the framework.
  - Test vectors with Bitcoin addresses/keys were re-encoded with
    `contrib/deeponion/convert_test_vectors.py`; BIP324 packet vectors were regenerated for the
    DeepOnion magic; hardcoded genesis-derived hashes and nonces were regenerated.
  - Activation tests now test enforcement from block 1 (`feature_cltv`, `feature_dersig`,
    `feature_csv_activation`, `feature_bip68_sequence`, `feature_nulldummy`, `feature_segwit`,
    `p2p_segwit`); `feature_presegwit_node_upgrade` was removed. BIP30 is gone, so `feature_block`
    checks that a duplicate coinbase fails BIP34 (`bad-cb-height`).
  - BIP94 is enforced on every network, so `-test=bip94` is gone. `-testactivationheight` is gone too.
  - Signet tests pass an explicit `-signetchallenge`. `feature_signet` no longer replays Bitcoin's
    pregenerated signet blocks; it checks that a block solved for one challenge fails another.
  - `mining_mainnet` is skipped until `data/mainnet_alt.json` is regenerated for the DeepOnion
    mainnet genesis and PoW limit (Phase 3). `data/rpc_getblockstats.json` was regenerated with the
    test's `--gen-test-data`, and the `getchainparams-*.json` fixtures with `DeepOnion-util`.
  - Invalid bech32 vectors (`rpc_validateaddress`, `rpc_invalid_address_message`) were moved to the
    DeepOnion HRPs while keeping their error positions: repair the error, re-encode, re-apply it.
  - New tests: `src/test/deeponion_chainparams_tests.cpp`, `test/functional/deeponion_identity.py`.

### Phase 2: block format and PoS index data (done)
- Write the DeepOnion 2 consensus spec first: decisions 1 to 8 plus section 4. Phases 2 to 4 implement it.
- Header PoS marker (decision 2), `vchBlockSig`, PoW hash (decision 3), tx `nTime` or not (decision 1).
- `CBlockIndex` / `CDiskBlockIndex` PoS fields.

- Done notes:
  - The spec is `doc/deeponion-consensus-spec.md`. Section 2 (block format) is implemented. Sections
    3.2 (modifier for PoW blocks), 3.3 (kernel formula), 3.5 (signing key types) and 3.7
    (difficulty) contain proposals to review before Phase 3.
  - PoS marker: `nVersion` bit 30 (`BLOCK_VERSION_POS_BIT`), masked out by version bits.
  - `vchBlockSig` is serialized only for PoS blocks with transactions, so PoW blocks, `headers`
    messages and Bitcoin's test vectors are unchanged. `cmpctblock` carries it for PoS headers.
  - Transactions keep Bitcoin's format (decision 1: no `nTime`); nothing to change.
  - `src/pos/header.{h,cpp}`: `GetPoWHash`, `CheckHeaderProof` (used by header and block checks,
    headers presync, block index loading and `ReadBlock`) and `VersionBitsVersion`.
  - Block index: `nStakeModifier` (every block) and `prevoutStake` (PoS blocks). Phase 3 fills them.
  - Until Phase 3, PoS headers and blocks were rejected (`bad-pos-not-enabled`).
  - New tests: `src/test/deeponion_block_format_tests.cpp`, `test/functional/deeponion_block_format.py`.

### Phase 3: consensus (done)
- Separate PoW/PoS difficulty, rewards (decision 4), coinstake structure checks, block signature,
  stake modifier, kernel check (port `master:src/pos.cpp` into `src/pos/` with hooks per section 4,
  item 13, without node globals such as `GetAdjustedTime`, which Bitcoin 32 no longer has).
- PoS kernel per section 4 (amount weighting, modifier v2, timestamp mask), future-time limit,
  maximum reorg depth.
- Headers sync, chainwork and Fake Stake defences for PoS headers (section 4, item 4).
- Signet block-solution check working with PoS blocks (custom signets only).
- Exit check: a regtest network of several nodes mines PoW blocks, then stakes PoS blocks, and
  all nodes agree. Reorgs across PoW/PoS blocks are handled.

- Done notes:
  - The rules are section 3 of `doc/deeponion-consensus-spec.md`, now implemented; its proposals
    were taken as written, except that the block signature is a 65-byte compact recoverable
    signature (the key is recovered, then matched against P2PK, P2PKH or P2WPKH). Since changed:
    the signer is the key the kernel input reveals, and P2PK cannot stake (see Phase 4).
  - Code: `src/pos/{difficulty,kernel,reward,stake,sign}.{h,cpp}` plus hooks in `validation.cpp`
    (mempool, `CheckBlock`, `ContextualCheckBlockHeader`, `AcceptBlock`, `ConnectBlock`,
    `DisconnectBlock`, `GetBlockSubsidy`), `pow.cpp`, `coins.cpp`, `core_io.cpp` and
    `index/coinstatsindex.cpp` (which must treat coinstakes as `AddCoins` does and count the PoS
    reward as the block's subsidy, or its MuHash diverges and it asserts on the first PoS block).
    `pos/sign` is not in the kernel library.
  - `MAX_MONEY` is 25M (C++, Python framework and the IPC `maxMoney` constant).
  - PoW keeps Bitcoin's 2016-block retarget with BIP94, at 60 s blocks, reading only PoW blocks'
    `nBits`; `pow_tests` checks Bitcoin's vectors with Bitcoin's spacing.
  - A bad block signature is `BLOCK_MUTATED`: the hash does not commit to it, so it must never
    mark a block invalid.
  - Regtest keeps Bitcoin's PoW schedule (50 coins, halving every 150 blocks) and moves the end of
    PoW to height 1,000,000, so upstream tests are unchanged. `-powlastheight`, `-maxreorgdepth`
    and `-maxfutureblocktime` (regtest, debug options) test the mainnet rules.
  - RPC: `getblockheader` / `getblock` show `proofofstake`, `stakemodifier` and `prevoutstake`;
    a coinstake has no `fee`.
  - Upstream test changes: subsidy tests (`validation_tests`), `miner_tests` (new nonces for the
    new coinbase value; the PoW phase ends at 20,160 instead of halving at 210,000), the stale
    tip test steps past the 10-minute check interval, and the over-`MAX_MONEY` vectors in
    `tx_invalid.json` and `rpc_psbt.py` use 25M / 26M. The `getchainparams-*.json` fixtures were
    regenerated (60 s spacing).
  - Phase 2 tests now check that PoS headers pass without proof of work and that a staked block
    relays as a compact block, and that a forged signature does not poison the block.
  - New tests: `src/test/deeponion_pos_tests.cpp`, `test/functional/deeponion_pos.py` and the
    `test_framework/pos.py` staking helpers (`Staker`).
  - Left for Phase 5: Fake Stake hardening (spec 3.9), signet with PoS blocks, PoS-aware headers
    presync and `mining_mainnet` (all done there). Assumeutxo snapshots would need the stake
    modifier (open; see `doc/deeponion-launch.md`).

### Phase 4: wallet and staking (done; the public testnet is part of the launch)
- Cold staking (section 4, item 9): output type or taproot script path, wallet support for staker
  and owner roles.
- Coinstake creation on descriptor wallets (no legacy or BDB code; nothing to migrate), stake
  weight and balance, the staking thread and block signing, staking RPCs (`getstakinginfo`, a
  staking on/off switch).
- Extend `contrib/deeponion/localnet.sh` so it checks that a node stakes a PoS block and that all nodes accept it.
- Exit check: wallets stake on regtest and on a public testnet.

- Done notes:
  - Cold staking is consensus spec 3.8: a taproot leaf `OP_COINSTAKEVERIFY <staker> OP_CHECKSIG`
    (`0xbb`, `OP_SUCCESS187` in Bitcoin, tapscript only; it fails outside a coinstake). The wallet
    makes `tr(NUMS_H,{pk(OWNER),stake(STAKER)})`. A P2TR kernel signs its block with the staker
    key its leaf reveals. Code: `src/pos/coldstake.h`, hooks in
    `script/interpreter.cpp` (`BaseSignatureChecker::CheckCoinStake`), `script/script.cpp`,
    `script/descriptor.cpp` (`stake()`), `script/sign.cpp` (signing the leaf) and
    `pos/stake.cpp`.
  - The node side of staking is `src/node/staker.cpp`, reached through `interfaces::Chain`
    (`getStakeContext`, `createStakeBlockTemplate`, `submitStakeBlock`); a PoS template is the
    block assembler's with a coinbase that pays nothing. `pos::FinishStakeBlock` inserts the
    coinstake and recomputes the commitments.
  - The wallet side is `src/wallet/stake.cpp`: a staking thread (`-staking`, default on except on
    regtest; `setstaking`) looks for a kernel every 0.5 s, once per tip and timestamp, in each
    unlocked wallet. The coinstake pays a fresh P2WPKH address (a cold-staking one pays the
    kernel's script back, as it must); it adds coins of the same
    script below `-stakecombinethreshold` (100) and splits in two above twice
    `-stakesplitthreshold` (1,000). `-reservebalance` keeps coins out of staking. Kernel coins must
    be at the minimum stake depth from the block being staked.
  - The wallet treats coinstakes like coinbases (`CWalletTx::IsCoinBase`): they mature after 100
    blocks and are abandoned, freeing their inputs, when their block is disconnected.
  - Cold staking in the wallet (`src/wallet/coldstake.cpp`): the owner creates an address with
    `delegatestakeaddress <staker key>` (owner key from the wallet's HD chain); the staker imports
    the returned descriptor with `importstakedelegation`, which adds it with the staker's private
    key. Coins the wallet can stake but not spend are left out of its balance and coin selection
    (`IsStakeOnly`). An owner stakes their own coins from P2PKH/P2WPKH outputs, or by
    delegating to a key of their own.
  - Quantum hardening, after Phase 4 (consensus spec 3.10): the block signer is the key the kernel
    input reveals (`pos::GetKernelSigner`), not the coinstake's first output, so stakes may pay
    a fresh address; P2PK cannot stake; cold-staking outputs have no key path, so a soft fork
    can disable taproot key path spends; and taproot leaf versions other than `0xc0` are
    reserved for a post-quantum soft fork, blocks included.
  - RPCs: `getstakinginfo`, `setstaking`, `delegatestakeaddress`, `importstakedelegation` and,
    on regtest, `generatestake` (stakes at the first timestamps whose kernels meet the target).
  - Not done: staking from a locked wallet (master's "staking only" unlock), a GUI (Phase 6) and
    the public testnet, which is part of the launch (`doc/deeponion-launch.md`).
  - New tests: `src/test/deeponion_coldstake_tests.cpp`, `test/functional/deeponion_staking.py`;
    `localnet.sh start` now stakes a block and checks that every node accepts it.

### Phase 5: networking and launch (code done; the launch is next)
- Tor stays deferred (decision 7). DNS and onion seeds.
- PoS header hardening left from Phase 3 (spec 3.9), signet with PoS blocks, `mining_mainnet`.
- Testnet launch, then mainnet genesis.

- Done notes:
  - Done before Phase 4 by choice: the code and tooling only. The launch itself waits for wallet
    staking; `doc/deeponion-launch.md` is the checklist.
  - Fake Stake defences (spec 3.9): kernel checked before storing whenever certain
    (`ChainstateManager::PreCheckProofOfStake`), unrequested blocks with unknown kernels or reused
    stakes are not stored (`m_stake_seen`), the stake modifier is set when a block is stored, and a
    per-peer budget of 1,000 PoS headers off the active chain (`MAX_SIDE_POS_HEADERS`, refilled
    once per 60 s) in `net_processing.cpp`. "Accept PoS headers only near the tip" became the
    budget: headers extending the tip are already bounded by the future-time limit.
  - Headers presync checks PoW and PoS headers each against the last of their kind
    (`pos::DifficultyTransitionChecker`, `pos::PermittedPoSTransition`).
  - Signet: PoS blocks work with signet solutions unchanged; the PoS signature must be made after
    the solution is inserted (unit test `signet_pos_block`).
  - `mining_mainnet` runs again on 2016 DeepOnion mainnet blocks
    (`contrib/deeponion/gen_mainnet_alt.py` with the `grind_nonce.c` grinder).
  - Seeds: none yet. `contrib/seeds` now targets DeepOnion user agents; Bitcoin's seed lists were
    removed. `contrib/seeds/README.md` says what to fill in.
  - New tests: `test/functional/deeponion_fake_stake.py`; `deeponion_pos_tests` gained presync
    and signet cases.

### Phase 6: GUI
- Qt 6 GUI: staking status, branding, themes.

## Local test network

`contrib/deeponion/localnet.sh start` wipes the previous run and starts 3 nodes on a brand new
chain from genesis. Node 0 CPU-mines 101 blocks; the script then checks that a transaction relays,
gets mined and confirms on node 1. A background loop then keeps node 0 mining a block every 5 s.
It fails if a node dies, the nodes disagree on the tip, or any `debug.log` contains errors.

- `status`, `check`, `logs <n>`, `cli <n> <rpc>` and `stop` work on the running network.
- Settings are environment variables: `BIN_DIR`, `DAEMON`/`CLI` (binary names), `CHAIN`, `NODES`,
  `BASE_PORT`, `MINE_INTERVAL`, `EXTRA_ARGS`.
- It defaults to `regtest` with the renamed binaries (`DeepOniond`, `DeepOnion-cli`).
- Run it as a quick smoke test at the end of every phase. It also stakes a block from node 0 and
  checks that every node accepts it.

## Building and testing this branch (Ubuntu 26.04)

    sudo apt-get install build-essential cmake ninja-build pkgconf python3 libboost-dev libevent-dev \
        libsqlite3-dev libzmq3-dev capnproto libcapnp-dev systemtap-sdt-dev \
        qt6-base-dev qt6-tools-dev qt6-l10n-tools qt6-tools-dev-tools libgl-dev libqrencode-dev
    cmake -B build -G Ninja -DBUILD_GUI=ON -DWITH_ZMQ=ON -DENABLE_IPC=ON
    cmake --build build -j"$(nproc)"
    ctest --test-dir build -j"$(nproc)"                         # unit tests
    build/test/functional/test_runner.py -j"$(nproc)"           # functional tests
    ctest --test-dir build -R <test_name>                       # one unit test suite
    build/test/functional/test_runner.py wallet_basic.py        # one functional test
