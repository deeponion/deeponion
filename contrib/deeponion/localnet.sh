#!/usr/bin/env bash
# Copyright (c) 2026 The DeepOnion developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit.
#
# Spin up a throwaway local network of nodes on a brand new chain, CPU-mine it
# from the genesis block, stake a block, and check that the nodes stay healthy
# and in sync.
#
#   contrib/deeponion/localnet.sh start    wipe old data, start nodes, mine, stake, check
#   contrib/deeponion/localnet.sh status   heights, tips, peers, mempool per node
#   contrib/deeponion/localnet.sh check    re-run the health checks (exit 1 on failure)
#   contrib/deeponion/localnet.sh logs [n] tail node n's debug.log (default 0)
#   contrib/deeponion/localnet.sh cli <n> <rpc> [args...]   run an RPC on node n
#   contrib/deeponion/localnet.sh stop     stop the miner and all nodes
#
# Settings (environment variables):
#   BIN_DIR         directory with the binaries     (default: <repo>/build/bin)
#   DAEMON, CLI     binary names                    (default: DeepOniond, DeepOnion-cli)
#   CHAIN           chain to run                    (default: regtest)
#   NODES           number of nodes                 (default: 3)
#   BASE_DIR        data root, wiped on start       (default: ${TMPDIR:-/tmp}/deeponion-localnet)
#   BASE_PORT       P2P port of node 0; node n uses BASE_PORT+n, RPC uses BASE_PORT+100+n
#                                                   (default: 19400)
#   INITIAL_BLOCKS  blocks mined at start           (default: 101, makes the first coinbase spendable)
#   MINE_INTERVAL   seconds between blocks mined by the background miner (default: 5, 0 = no miner)
#   EXTRA_ARGS      extra arguments for every node (e.g. "-debug=net")
#
# Node 0 is the miner. Its background loop calls generatetoaddress, which grinds
# proof-of-work on the CPU inside the node.

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BIN_DIR="${BIN_DIR:-${REPO_ROOT}/build/bin}"
DAEMON="${DAEMON:-DeepOniond}"
CLI="${CLI:-DeepOnion-cli}"
CHAIN="${CHAIN:-regtest}"
NODES="${NODES:-3}"
BASE_DIR="${BASE_DIR:-${TMPDIR:-/tmp}/deeponion-localnet}"
BASE_PORT="${BASE_PORT:-19400}"
INITIAL_BLOCKS="${INITIAL_BLOCKS:-101}"
MINE_INTERVAL="${MINE_INTERVAL:-5}"
EXTRA_ARGS="${EXTRA_ARGS:-}"

MARKER="${BASE_DIR}/.deeponion-localnet"
MINER_PID_FILE="${BASE_DIR}/miner.pid"
MINER_LOG="${BASE_DIR}/miner.log"
SYNC_TIMEOUT=60

# Log lines that indicate a real problem. Bitcoin Core tags errors with [error];
# the others catch crashes, assertion failures and data corruption.
ERROR_PATTERN='\[error\]|EXCEPTION|Assertion|terminate called|[Cc]orrupt|Fatal'

info() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
ok()   { printf '\033[1;32m ok\033[0m %s\n' "$*"; }
fail() { printf '\033[1;31mFAIL\033[0m %s\n' "$*" >&2; }
die()  { fail "$*"; exit 1; }

datadir()  { echo "${BASE_DIR}/node$1"; }
p2p_port() { echo $((BASE_PORT + $1)); }
rpc_port() { echo $((BASE_PORT + 100 + $1)); }

cli() {
    local n="$1"; shift
    "${BIN_DIR}/${CLI}" -chain="${CHAIN}" -datadir="$(datadir "$n")" -rpcport="$(rpc_port "$n")" "$@"
}

debug_log() {
    find "$(datadir "$1")" -maxdepth 2 -name debug.log -print -quit 2>/dev/null
}

node_running() {
    cli "$1" getblockcount >/dev/null 2>&1
}

check_binaries() {
    for b in "${DAEMON}" "${CLI}"; do
        [[ -x "${BIN_DIR}/${b}" ]] || die "${BIN_DIR}/${b} not found; build first (cmake --build build) or set BIN_DIR"
    done
}

stop_miner() {
    if [[ -f "${MINER_PID_FILE}" ]]; then
        local pid
        pid="$(cat "${MINER_PID_FILE}")"
        if kill -0 "${pid}" 2>/dev/null; then
            kill "${pid}" 2>/dev/null || true
        fi
        rm -f "${MINER_PID_FILE}"
    fi
}

cmd_stop() {
    [[ -d "${BASE_DIR}" ]] || { info "nothing to stop (${BASE_DIR} does not exist)"; return 0; }
    stop_miner
    local n
    for ((n = 0; n < NODES; n++)); do
        if node_running "$n"; then
            cli "$n" stop >/dev/null 2>&1 || true
        fi
    done
    # Wait for the daemons to exit so a following start can reuse the ports.
    for ((n = 0; n < NODES; n++)); do
        local pidfile
        pidfile="$(find "$(datadir "$n")" -maxdepth 2 -name '*.pid' -print -quit 2>/dev/null || true)"
        if [[ -n "${pidfile}" ]]; then
            local pid
            pid="$(cat "${pidfile}" 2>/dev/null || true)"
            for _ in $(seq 1 60); do
                [[ -n "${pid}" ]] && kill -0 "${pid}" 2>/dev/null || break
                sleep 0.5
            done
        fi
    done
    info "stopped"
}

wipe_base_dir() {
    if [[ -e "${BASE_DIR}" ]]; then
        # Only delete a directory this script created, never an arbitrary path.
        [[ -f "${MARKER}" ]] || die "${BASE_DIR} exists but was not created by this script; refusing to delete it"
        rm -rf "${BASE_DIR}"
    fi
    mkdir -p "${BASE_DIR}"
    touch "${MARKER}"
}

start_node() {
    local n="$1" peers=() m
    for ((m = 0; m < NODES; m++)); do
        [[ "$m" -ne "$n" ]] && peers+=("-addnode=127.0.0.1:$(p2p_port "$m")")
    done
    mkdir -p "$(datadir "$n")"
    # shellcheck disable=SC2086 # EXTRA_ARGS is intentionally word-split
    "${BIN_DIR}/${DAEMON}" \
        -chain="${CHAIN}" \
        -datadir="$(datadir "$n")" \
        -port="$(p2p_port "$n")" \
        -rpcport="$(rpc_port "$n")" \
        -bind=127.0.0.1 \
        -rpcbind=127.0.0.1 -rpcallowip=127.0.0.1 \
        -listen=1 -discover=0 -dnsseed=0 -fixedseeds=0 -listenonion=0 -natpmp=0 \
        -server=1 -fallbackfee=0.0001 \
        "${peers[@]}" \
        ${EXTRA_ARGS} \
        -daemonwait >/dev/null \
        || die "node $n failed to start; see $(datadir "$n")"
}

wait_for_peers() {
    local want=$((NODES - 1)) n
    for ((n = 0; n < NODES; n++)); do
        local got=0
        for _ in $(seq 1 "${SYNC_TIMEOUT}"); do
            got="$(cli "$n" getconnectioncount)"
            [[ "${got}" -ge "${want}" ]] && break
            sleep 1
        done
        [[ "${got}" -ge "${want}" ]] || die "node $n has ${got} peers, expected ${want}"
    done
    ok "all ${NODES} nodes connected to each other"
}

# Wait until every node reports the same best block hash.
wait_for_sync() {
    local tip n
    for _ in $(seq 1 "${SYNC_TIMEOUT}"); do
        tip="$(cli 0 getbestblockhash)"
        local same=1
        for ((n = 1; n < NODES; n++)); do
            [[ "$(cli "$n" getbestblockhash)" == "${tip}" ]] || { same=0; break; }
        done
        if [[ "${same}" -eq 1 ]]; then
            return 0
        fi
        sleep 1
    done
    return 1
}

start_miner() {
    local addr="$1"
    # Re-invoke this script's cli helper in a detached loop.
    (
        trap 'exit 0' TERM INT
        while true; do
            if ! cli 0 generatetoaddress 1 "${addr}" >/dev/null 2>>"${MINER_LOG}"; then
                echo "$(date -u +%FT%TZ) generatetoaddress failed" >>"${MINER_LOG}"
            fi
            sleep "${MINE_INTERVAL}"
        done
    ) </dev/null >/dev/null 2>&1 &
    echo $! >"${MINER_PID_FILE}"
    disown
}

# Node 0 stakes a block from its mined coins (generatestake on regtest, the
# staking thread elsewhere), and every node must accept it as its tip.
stake_block() {
    info "node 0 staking a block"
    local hash="" before n
    before="$(cli 0 getblockcount)"
    if [[ "${CHAIN}" == "regtest" ]]; then
        hash="$(cli 0 generatestake 1 | tr -d '[:space:]"[]')"
    else
        cli 0 setstaking true >/dev/null
        for _ in $(seq 1 "${SYNC_TIMEOUT}"); do
            if [[ "$(cli 0 getblockcount)" -gt "${before}" ]]; then
                hash="$(cli 0 getbestblockhash)"
                break
            fi
            sleep 1
        done
        cli 0 setstaking false >/dev/null
    fi
    [[ -n "${hash}" ]] || die "node 0 did not stake a block (getstakinginfo: $(cli 0 getstakinginfo | tr -d '\n'))"
    wait_for_sync || die "nodes did not converge on the staked block"
    for ((n = 0; n < NODES; n++)); do
        [[ "$(cli "$n" getbestblockhash)" == "${hash}" ]] || die "node $n did not accept staked block ${hash}"
        cli "$n" getblock "${hash}" | grep -q '"proofofstake": true' || die "block ${hash} is not a PoS block on node $n"
    done
    ok "node 0 staked block ${hash} at height $((before + 1)); all nodes accepted it"
}

cmd_start() {
    check_binaries
    if [[ -d "${BASE_DIR}" ]]; then
        info "stopping any previous run"
        cmd_stop >/dev/null
    fi
    info "wiping ${BASE_DIR}"
    wipe_base_dir

    info "starting ${NODES} ${CHAIN} nodes (${DAEMON}, P2P ports $(p2p_port 0)-$(p2p_port $((NODES - 1))))"
    local n
    for ((n = 0; n < NODES; n++)); do
        start_node "$n"
    done
    ok "nodes started"

    [[ "$(cli 0 getblockcount)" -eq 0 ]] || die "node 0 is not at genesis; old data was not removed"
    ok "fresh chain at genesis $(cli 0 getblockhash 0)"

    wait_for_peers

    for ((n = 0; n < NODES; n++)); do
        cli "$n" createwallet "node$n" >/dev/null
    done
    local miner_addr
    miner_addr="$(cli 0 getnewaddress miner)"

    info "node 0 mining ${INITIAL_BLOCKS} blocks"
    cli 0 generatetoaddress "${INITIAL_BLOCKS}" "${miner_addr}" >/dev/null
    wait_for_sync || die "nodes did not converge on node 0's tip within ${SYNC_TIMEOUT}s"
    ok "all nodes at height $(cli 0 getblockcount)"

    if [[ "${NODES}" -gt 1 ]]; then
        info "sending a transaction from node 0 to node 1"
        local to txid
        to="$(cli 1 getnewaddress)"
        txid="$(cli 0 sendtoaddress "${to}" 1)"
        # The tx must reach node 1's mempool through P2P relay before it is mined.
        local seen=0
        for _ in $(seq 1 "${SYNC_TIMEOUT}"); do
            cli 1 getmempoolentry "${txid}" >/dev/null 2>&1 && { seen=1; break; }
            sleep 1
        done
        [[ "${seen}" -eq 1 ]] || die "transaction ${txid} did not relay to node 1"
        cli 0 generatetoaddress 1 "${miner_addr}" >/dev/null
        wait_for_sync || die "nodes did not converge after mining the transaction"
        local confs
        confs="$(cli 1 gettransaction "${txid}" | sed -n 's/.*"confirmations": \([0-9]*\).*/\1/p')"
        [[ "${confs:-0}" -ge 1 ]] || die "transaction ${txid} not confirmed in node 1's wallet"
        ok "transaction relayed, mined and confirmed on node 1"
    fi

    stake_block


    if [[ "${MINE_INTERVAL}" != "0" ]]; then
        start_miner "${miner_addr}"
        ok "background miner running on node 0: 1 block every ${MINE_INTERVAL}s (log: ${MINER_LOG})"
    fi

    cmd_check
    echo
    cmd_status
    echo
    info "data in ${BASE_DIR}; stop with: $0 stop"
}

cmd_check() {
    local failed=0 n
    for ((n = 0; n < NODES; n++)); do
        if ! node_running "$n"; then
            fail "node $n is not running"
            failed=1
        fi
    done
    if [[ "${failed}" -eq 0 ]]; then
        if wait_for_sync; then
            ok "all nodes agree on tip $(cli 0 getbestblockhash) at height $(cli 0 getblockcount)"
        else
            fail "nodes disagree on the best block"
            failed=1
        fi
    fi
    if [[ -f "${MINER_PID_FILE}" ]] && ! kill -0 "$(cat "${MINER_PID_FILE}")" 2>/dev/null; then
        fail "background miner has died (see ${MINER_LOG})"
        failed=1
    fi
    if [[ -s "${MINER_LOG}" ]]; then
        fail "miner reported errors:"
        tail -n 5 "${MINER_LOG}" >&2
        failed=1
    fi
    for ((n = 0; n < NODES; n++)); do
        local log hits
        log="$(debug_log "$n")"
        [[ -n "${log}" ]] || continue
        hits="$(grep -E "${ERROR_PATTERN}" "${log}" || true)"
        if [[ -n "${hits}" ]]; then
            fail "node $n debug.log has errors (${log}):"
            echo "${hits}" | tail -n 10 >&2
            failed=1
        fi
    done
    if [[ "${failed}" -eq 0 ]]; then
        ok "no errors in node logs"
        return 0
    fi
    return 1
}

cmd_status() {
    printf '%-6s %-8s %-18s %-6s %-8s\n' node height tip peers mempool
    local n
    for ((n = 0; n < NODES; n++)); do
        if node_running "$n"; then
            printf '%-6s %-8s %-18s %-6s %-8s\n' "$n" \
                "$(cli "$n" getblockcount)" \
                "$(cli "$n" getbestblockhash | cut -c1-16).." \
                "$(cli "$n" getconnectioncount)" \
                "$(cli "$n" getmempoolinfo | sed -n 's/.*"size": \([0-9]*\).*/\1/p')"
        else
            printf '%-6s %s\n' "$n" "not running"
        fi
    done
}

cmd_logs() {
    local log
    log="$(debug_log "${1:-0}")"
    [[ -n "${log}" ]] || die "no debug.log for node ${1:-0}"
    tail -n 50 -f "${log}"
}

case "${1:-}" in
    start)  cmd_start ;;
    stop)   cmd_stop ;;
    status) cmd_status ;;
    check)  cmd_check ;;
    logs)   cmd_logs "${2:-0}" ;;
    cli)    shift; [[ $# -ge 2 ]] || die "usage: $0 cli <node> <rpc> [args...]"; cli "$@" ;;
    *)      sed -n '7,30p' "$0" | sed 's/^# \{0,1\}//'; exit 1 ;;
esac
