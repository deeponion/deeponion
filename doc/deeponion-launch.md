# DeepOnion 2 launch checklist

What has to happen, in order, to launch the DeepOnion 2 testnet and then mainnet. The code for
everything up to the launch itself is on this branch (porting plan, Phases 1 to 5); items marked
**decision** need a choice first.

## Before the testnet launch

1. **Wallet staking (Phase 4, done).** `contrib/deeponion/localnet.sh start` stakes a block and
   checks that every node accepts it. On the testnet, check the staking thread (`-staking`, on by
   default there) and cold staking between two machines.
2. **Network parameters (decision).** Review in `src/kernel/chainparams.cpp`:
   - `powLimit` is provisional (`000001ff...`, nBits `0x1e01ffff`): it sets the work of the first
     PoW blocks. A launch with real miners may want it harder.
   - `pow_last_height` (20,160: 14 days of PoW), `stake_min_depth` (1,440), `max_reorg_depth`
     (500) and the 16 s stake timestamp mask.
   - Whether to re-mine the genesis blocks with a launch-day timestamp message
     (`contrib/deeponion/mine_genesis.py`). Changing a genesis changes the hardcoded hashes,
     the assumeutxo data and the test fixtures that depend on it (see Phase 1 notes).
3. **Seeds.** Run a DNS seeder for the testnet and add it to `vSeeds`; add fixed seeds when there
   are stable nodes (`contrib/seeds/README.md`). Seed node operators run with `-listen` and
   publish onion addresses if they use Tor (decision 7: external Tor only).
4. **Fake Stake defences** (consensus spec 3.9) are in place: kernel checks before storing,
   the seen-stake set, the per-peer budget for PoS headers off the active chain, and PoS-aware
   headers presync. Check them on the testnet with a node that floods PoS headers and blocks.

## Running the testnet

- Start several seed and staking nodes from genesis; mine the PoW phase (CPU is enough at the
  provisional limit), then confirm staking takes over at `pow_last_height`.
- Watch reorgs across the PoW/PoS switch and the maximum reorg depth.
- After the testnet has history, set `nMinimumChainWork` and `defaultAssumeValid` for it, which
  also turns on headers presync for new nodes.

## Mainnet

1. Freeze the consensus parameters (decision) and, if chosen, mine the mainnet genesis block.
2. Seeds as for the testnet. Releases, signing and binaries are outside this repository's scope
   so far.
3. After launch, update `nMinimumChainWork`, `defaultAssumeValid` and `chainTxData` with each
   release. Assumeutxo snapshots for mainnet also need the stake modifier in their metadata
   (not implemented: no mainnet `m_assumeutxo_data` until then).

## Known gaps

- Presync and minimum chain work protect against cheap header chains only as far as chainwork
  does; a PoS header's work comes from its `nBits`, which a header can claim without a kernel
  (bounded by the retarget limits and timestamps, and by the per-peer budget off the tip).
- Signet: PoS blocks work with a signet solution (the PoS signature is made last); there is no
  DeepOnion signet and none is planned (`doc/deeponion-porting-plan.md`).
