# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Branch `deeponion-2-bitcoin32` is **DeepOnion 2**: Bitcoin Core v32.1 plus DeepOnion's hybrid
PoW/PoS consensus, on a brand new chain with its own genesis. It has no compatibility obligation
to the old DeepOnion chain (`master`, Bitcoin 0.16): no old-block sync, no peer compatibility, no
wallet/BDB migration. `master` is only a reference for the PoS design.

Read these before changing consensus or wallet staking code:
- `doc/deeponion-consensus-spec.md`: the normative rules (block format, kernel, coinstake, block
  signature, rewards, difficulty, cold staking, Fake Stake defences, quantum upgrade path).
  Code comments cite its section numbers; keep the spec in step with consensus changes.
- `doc/deeponion-porting-plan.md`: design decisions and phase status (phases 0–5 done; Phase 6
  GUI not started).
- `doc/deeponion-launch.md`: testnet/mainnet launch procedure.

## Build and test

Build dir is `build/` (Ninja, RelWithDebInfo, wallet + GUI + ZMQ + IPC). Binaries are renamed:
`build/bin/DeepOniond`, `DeepOnion-cli`, `DeepOnion-qt`, `DeepOnion-tx`, `DeepOnion-wallet`; the
unit-test binary keeps its upstream name, `test_bitcoin`.

    cmake -B build -G Ninja -DBUILD_GUI=ON -DWITH_ZMQ=ON -DENABLE_IPC=ON
    cmake --build build -j"$(nproc)"
    ctest --test-dir build -j"$(nproc)"                       # all unit tests
    build/bin/test_bitcoin --run_test=deeponion_pos_tests     # one Boost suite (or suite/case)
    build/test/functional/test_runner.py -j"$(nproc)"         # full functional suite (~35 min)
    build/test/functional/test_runner.py deeponion_staking.py # one functional test
    contrib/deeponion/localnet.sh start | status | check | stop   # 3-node regtest smoke test

Every change must leave both `ctest` and the full functional suite passing, and the localnet smoke
test (which mines and then stakes a block) healthy. Upstream tests whose expectations change under
DeepOnion rules are updated in the same commit.

While a test suite runs in the background, do not rebuild binaries and do not edit anything under
`test/functional/` (the runner executes Python straight from the source tree).

## Conventions

- Every change to upstream Bitcoin Core code carries a `// DeepOnion:` comment explaining it
  (`# DeepOnion:` in Python/CMake). New DeepOnion-only files carry the DeepOnion copyright header.
- Internal Bitcoin identifiers stay as they are (`CBlock`, `test_bitcoin`, `BITCOIN_` guards,
  etc.); only user-facing names change (binaries, `DOnion` data dir, `DOnion.conf`, ticker ONION2,
  RPC help, messages).
- Every consensus rule applies from genesis: there are no fork heights or BIP activation points.
- `tor/` is an untracked local folder: never commit it. Stage with `git add -A -- . ':!tor'`.

## Architecture (DeepOnion parts)

- `src/pos/` is the consensus core, in namespace `pos`, with no wallet dependency:
  - `header`: PoW hash (separate from the block ID), header proof, contextual header rules
    (PoW-only-until height, PoS timestamp granularity, max reorg depth).
  - `kernel`: stake modifier v2 and the kernel hash check.
  - `stake`: `CheckBlock`/`CheckProofOfStake`/`CheckCoinStake`, `IsStakeScript`,
    `GetKernelSigner` and `CheckBlockSignature`. The block signer is taken from the kernel input's
    scriptSig/witness, not the UTXO set, so the signature is checked before the coins are loaded.
  - `reward`, `difficulty`, `params`, `sign`, `coldstake.h` (taproot cold-staking leaf layout).
- Block format: a PoS block sets `BLOCK_VERSION_POS_BIT` in `nVersion` and serializes
  `vchBlockSig` after `vtx` (`src/primitives/block.h`). `vtx[1]` is the coinstake. The block index
  stores the stake modifier.
- `src/validation.cpp` calls into `pos::` at the header check, `CheckBlock`, `ConnectBlock`
  (coinstake check, reward limit, stake modifier) and when loading the block index; grep for `pos::`.
- Cold staking uses a script-path-only taproot output `tr(NUMS_H,{pk(OWNER),stake(STAKER)})`; the
  stake leaf is valid only inside a coinstake (`src/script/interpreter.cpp`, `src/script/sign.cpp`).
  Unknown taproot leaf versions on a kernel input skip the block signature check; this is the
  reserved hook for a future post-quantum soft fork (spec 3.10).
- Wallet staking: `src/wallet/stake.cpp` builds and signs coinstakes (non-cold stakes pay a fresh
  P2WPKH address); `src/wallet/coldstake.*` recognises cold-staking outputs; `src/node/staker.*` is
  the staking thread (`-staking`, off on regtest where tests stake on demand);
  `src/wallet/rpc/staking.cpp` has the staking RPCs (`getstakinginfo`, `setstaking`,
  `generatestake` for on-demand staking in tests, `delegatestakeaddress`).
- Tests: unit suites `src/test/deeponion_*_tests.cpp`; functional tests
  `test/functional/deeponion_*.py`, using the PoS helpers in `test/functional/test_framework/pos.py`.
- `contrib/deeponion/`: `localnet.sh`, genesis mining tools (`mine_genesis.py`, `grind_nonce.c`).

For everything else, upstream Bitcoin Core docs apply (`doc/developer-notes.md`, `CONTRIBUTING.md`).
