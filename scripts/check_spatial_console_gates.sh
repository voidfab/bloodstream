#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
export PATH="${HOME}/.blood/bin:${PATH}"

cd "${REPO_ROOT}"

now_ms() {
    python3 -c 'import time; print(time.monotonic_ns() // 1_000_000)'
}

run_gate() {
    local label="$1"
    shift
    local t0 t1 dt
    echo "==> ${label}"
    t0="$(now_ms)"
    "$@"
    t1="$(now_ms)"
    dt=$((t1 - t0))
    echo "    ok (${dt} ms): ${label}"
}

run_gate "check bs_window_live" blood check libs/bs_window_live
run_gate "lint bs_window_live" blood lint libs/bs_window_live
run_gate "check bs_spatial_console_live" blood check libs/bs_spatial_console_live
run_gate "lint bs_spatial_console_live" blood lint libs/bs_spatial_console_live
run_gate "check bs_spatial_console_native" blood check examples/bs_spatial_console_native
run_gate "lint bs_spatial_console_native" blood lint examples/bs_spatial_console_native

run_gate "test bs_window_live (tsan)" blood test libs/bs_window_live --engine native --tsan --timeout 90
run_gate "test bs_spatial_console_live" blood test bs_spatial_console_live --engine native
run_gate "test bs_spatial_console_native (metal debug)" \
    env MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=nslog \
    blood test bs_spatial_console_native --engine native --show-output
# Uses release monotonic-clock gate because `blood bench` is blocked upstream by bm_ui_draw service_wiring in blood 0.0.24.
run_gate "gate bs_spatial_console_native (release transition frame cost)" \
    blood test bs_spatial_console_native -k q95_transition_frame_cost_gate --engine native --release --show-output

echo "ALL SPATIAL CONSOLE GATES PASSED"
