# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

DeepOnion (ONION) is a hybrid PoW (X13) / PoS cryptocurrency. Its node is forked from Litecoin/Bitcoin Core (roughly the 0.16 era, C++11, autotools). The node embeds Tor and runs it in-process, so every peer connection goes over Tor and the node announces itself as a `.onion` hidden service. Release version is set in `configure.ac` (`_CLIENT_VERSION_*`). Network ports: P2P 17570, RPC 18580.

## Build

The `tor/` directory is a git submodule (Tor `release-0.4.8`). It must be checked out first: `git submodule update --init --recursive`.

Linux build, as CI runs it (`.github/workflows/c-cpp.yml`, Ubuntu 20.04):

```sh
./contrib/install_db4.sh `pwd`          # builds Berkeley DB 4.8 into ./db4 (needed for wallet)
./autogen.sh
export BDB_PREFIX=$PWD/db4
./configure LDFLAGS="-L${BDB_PREFIX}/lib -ldb_cxx-4.8" CPPFLAGS="-I${BDB_PREFIX}/include" \
  --with-miniupnpc --enable-hardening --disable-tests --disable-bench
make -j$(nproc)
```

`configure` also configures the Tor subproject (`AX_SUBDIRS_CONFIGURE([tor], ...)` in `configure.ac`), and `make` builds Tor's static libs before linking them into the binaries (`TOR_UTIL_LIBS`, `TOR_CRYPTO_LIBS`, `TOR_LIBS` at the top of `src/Makefile.am`). A Tor build failure therefore shows up as a DeepOnion build failure.

Building on a modern toolchain (verified on Ubuntu 26.04: GCC 15, Boost 1.90, glibc 2.43; full steps in `doc/build-unix.md` under "Build Instructions: Ubuntu 26.04"):
- Build BDB outside the tree, e.g. `./contrib/install_db4.sh /some/dir`, then pass `BDB_LIBS="-L$BDB_PREFIX/lib -ldb_cxx-4.8" BDB_CFLAGS="-I$BDB_PREFIX/include"` to `configure`.
- If miniupnpc, zmq or qrencode dev packages are missing, configure with `--without-miniupnpc`. zmq and qrencode are detected automatically and switched off when absent.
- These compatibility fixes are already in the tree; keep them working on old toolchains too (CI runs Ubuntu 20.04 with Boost 1.71):
  - `configure.ac` skips the `boost_system` library check for Boost >= 1.69.
  - Tor is built with `-D_GNU_SOURCE -include signal.h` to work around the glibc `SYS_SECCOMP` clash.
  - `install_db4.sh` passes `-Wno-error=implicit-*` to BDB's configure.

Binaries: `src/DeepOniond`, `src/DeepOnion-cli`, `src/DeepOnion-tx`, `src/qt/DeepOnion-qt`. For other platforms and the `depends/` cross-build system, see `doc/build-*.md` and `depends/README.md`.

## Tests

The tests are known to fail and are not built for this repository (CI uses `--disable-tests`). Do not run them or try to fix them. Verify a change by building it.

## Architecture: where DeepOnion differs from upstream Bitcoin/Litecoin

Most of `src/` is standard Bitcoin Core layout (`validation.cpp`, `net*.cpp`, `wallet/`, `rpc/`, `qt/`, `script/`, `consensus/`). Many files keep their `bitcoin` names (`bitcoind.cpp`, `test_bitcoin.cpp`, `qt/bitcoingui.cpp`) even though they build DeepOnion binaries. The DeepOnion-specific pieces:

- **Embedded Tor**: `torservice.cpp` calls `tor_main()` from the linked Tor libs on its own thread (`StartTor`, called from `init.cpp`). It handles pluggable transports (`-torplugin` / `-torpluginpath`, obfs4 / meek; see `doc/setup-obfs4.md`, `doc/setup-meek.md`). `torcontrol.cpp` is the upstream Tor control-port client that creates the hidden service.
- **Proof of Stake**: `pos.cpp/.h` (`CheckProofOfStake`, stake kernel). PoS-aware logic runs through `validation.cpp`, `chain.cpp` (block index flags), `txdb.cpp`, `miner.cpp` (staking) and `wallet/wallet.cpp` (coinstake creation). PoW difficulty is in `pow.cpp`. Both PoW and PoS retarget every block.
- **X13 PoW hash**: `HashX13` in `hash.h`, built on the sph_* C implementations in `src/crypto/` (blake, bmw, groestl, jh, keccak, skein, luffa, cubehash, shavite, simd, echo, hamsi, fugue). Used by `primitives/block.cpp` for the block hash.
- **Privacy features**: `stealth.cpp` (stealth addresses), `smessage.cpp` (encrypted secure messaging), `rpc/deepsend.cpp` (DeepSend anonymous-transaction RPCs).
- **Chain parameters**: `chainparams.cpp` (genesis, checkpoints, seeds) and `checkpoints.cpp`.
- **Qt GUI extras**: themes (`qt/theme*.cpp`, `qt/thememanager.cpp`) and `qt/blockchaindialog.cpp` / `qt/downloader.cpp` (in-GUI file download dialog).

## Conventions

Upstream Bitcoin Core developer notes apply (`doc/developer-notes.md`): coding style, `LOCK` / `cs_main` locking discipline, RPC help format.
