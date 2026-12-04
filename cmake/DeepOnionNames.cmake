# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

# DeepOnion: user-facing executable names.
#
# The CMake targets keep their upstream Bitcoin Core names so that upstream
# build changes keep merging cleanly; only the produced file names change.
# Test and benchmark binaries (test_bitcoin, bench_bitcoin, ...) keep their
# upstream names because they are internal.
set(DEEPONION_EXECUTABLE_NAMES
  bitcoin            DeepOnion
  bitcoind           DeepOniond
  bitcoin-node       DeepOnion-node
  bitcoin-cli        DeepOnion-cli
  bitcoin-tx         DeepOnion-tx
  bitcoin-util       DeepOnion-util
  bitcoin-wallet     DeepOnion-wallet
  bitcoin-chainstate DeepOnion-chainstate
  bitcoin-qt         DeepOnion-qt
  bitcoin-gui        DeepOnion-gui
)

set(_names ${DEEPONION_EXECUTABLE_NAMES})
while(_names)
  list(POP_FRONT _names _target _output_name)
  if(TARGET ${_target})
    set_target_properties(${_target} PROPERTIES OUTPUT_NAME ${_output_name})
  endif()
endwhile()
unset(_names)
unset(_target)
unset(_output_name)
