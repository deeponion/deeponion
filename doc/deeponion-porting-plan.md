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

1. **Transaction `nTime`: drop it (recommended).** It exists only for coin age and coinstake
   timing. Peercoin itself removed it (v0.12) and takes the time from the containing block instead.
   Dropping it keeps Bitcoin's transaction format, txid/sighash, PSBT, mempool and wallet code
   unchanged, which removes most of the port's mechanical risk. Coin age then uses the block time
   of the input's confirming block, which `CBlockIndex` already provides.
2. **How a header identifies itself as PoS: make it explicit (recommended).** Master guesses from the
   hash (`CBlockHeader::IsProofOfStake()`: "does the hash start with `00000`"). Bitcoin 32's
   headers-first sync, headers presync (`src/headerssync.*`) and anti-DoS minimum-work checks assume
   headers carry their own work. Options:
   - a reserved `nVersion` bit marking PoS headers, with chainwork computed from `nBits` for both
     kinds, so PoS headers carry no hash proof but still add work;
   - Blackcoin/Peercoin-style handling, where PoS headers are accepted with limited trust until the
     full block is checked.

   This choice shapes `AcceptBlockHeader`, `GetBlockProof` and the presync logic, so it comes first.
3. **PoW hash: X13 or SHA256d.** X13 keeps DeepOnion's identity and its separation from Bitcoin
   ASICs. SHA256d keeps upstream code untouched. If PoW only bootstraps the chain before switching
   to pure PoS (common for PoS coins), SHA256d is simpler.
4. **PoW phase length and reward schedule.** Master: 8 ONION per PoW block, halving every 131,400 PoW
   blocks, coin-age PoS reward 10% / 5% / 1%. For a new chain, set the premine, the PoW cutoff
   height (or none) and the PoS reward model (coin-age percentage vs. a fixed per-block reward).
5. **Soft forks: all active from genesis.** BIP34/65/66, CSV, segwit and taproot get height 0 or 1
   in the new chain params. No BIP9 deployments are needed at launch.
6. **Segwit and the coinstake.** With the coinstake at `vtx[1]`, the witness commitment and merkle
   handling need the adjustments from `segwit_pos`. Decide whether the commitment lives in the
   coinbase (as in Bitcoin) or in the coinstake.
7. **Tor: embedded or external.** Bitcoin 32 already supports onion networking with an external Tor
   (`-proxy`, `-onlynet=onion`, `-listenonion` with the control port). Embedding Tor, as master does,
   means maintaining a Tor build inside CMake again.
8. **Extras.** Stealth addresses, secure messaging and DeepSend: keep, rewrite or drop each.

## 3. Phases

Each phase ends with the branch building and Bitcoin's unit tests (`ctest`) and functional tests
(`build/test/functional/test_runner.py`) passing. Tests whose expectations change with DeepOnion
rules are updated in the same change. New PoS behaviour gets new unit tests and regtest functional
tests.

### Phase 0: baseline (done)
- Bitcoin Core v32.1 builds unmodified on Ubuntu 26.04 with CMake, including wallet, GUI, ZMQ and IPC.
- All 377 unit tests pass. The functional suite passes: 283 tests pass and 19 are skipped. The skipped ones need optional
  extras: the Python `zmq` and `pycapnp` modules, USDT tracing, or downloaded previous releases.

### Phase 1: identity and chain parameters
- Rename binaries (`DeepOniond`, `DeepOnion-cli`, `DeepOnion-tx`, `DeepOnion-qt`, `DeepOnion-wallet`),
  the data dir, the config file and the client name.
- New main/test/regtest params: message start, ports, base58 prefixes, bech32 HRP, seeds, a newly
  mined genesis for each network. Decide whether signet and testnet4 stay.
- Soft forks active from genesis (decision 5). Add the PoS `Consensus::Params` fields.

### Phase 2: block format and PoS index data
- Header PoS marker (decision 2), `vchBlockSig`, PoW hash (decision 3), tx `nTime` or not (decision 1).
- `CBlockIndex` / `CDiskBlockIndex` PoS fields.

### Phase 3: consensus
- Separate PoW/PoS difficulty, rewards (decision 4), coinstake structure checks, block signature,
  stake modifier, kernel check (port `master:src/pos.cpp` into `src/kernel/` / `src/validation.cpp`
  without node globals such as `GetAdjustedTime`, which Bitcoin 32 no longer has).
- Headers sync and chainwork for PoS headers.
- Exit check: a regtest network of several nodes mines PoW blocks, then stakes PoS blocks, and
  all nodes agree. Reorgs across PoW/PoS blocks are handled.

### Phase 4: wallet and staking
- Coinstake creation on descriptor wallets (no legacy or BDB code; nothing to migrate), stake
  weight and balance, the staking thread and block signing, staking RPCs (`getstakinginfo`, a
  staking on/off switch).
- Exit check: wallets stake on regtest and on a public testnet.

### Phase 5: networking and launch
- Tor decision (decision 7), onion seeds, DNS seeds.
- Testnet launch, then mainnet genesis.

### Phase 6: extras and GUI
- Stealth addresses, secure messaging, DeepSend (decision 8).
- Qt 6 GUI: staking status, branding, themes.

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
