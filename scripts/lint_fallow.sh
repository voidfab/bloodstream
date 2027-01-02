#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

FALLOW_VERSION="0.2.0"
FALLOW_REPO="fallow-rs/blood-fallow"
SHA256_MACOS_ARM64="76d8bcf972c1543ef4a36991c9f442fcdd72ccfa72aa17cb97100c6f9ae9d664"
SHA256_LINUX_ARM64="fb7b6b8ae5eb27cdccab29c28c6d4b9097e61b25b12c52bccfc95f02c5e3c38e"
SHA256_LINUX_X86_64="d94ba8bbc8b3299751a705675ebb83e6a0f0cc823e09f388629cee593fb14e1c"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

usage() {
    cat <<'EOF'
Usage: scripts/lint_fallow.sh [--check] [--json] [-- <blood-fallow args...>] [blood-fallow args...]

Downloads (if needed), SHA-256 verifies, caches, and runs blood-fallow v0.2.0
against the repository root. Fails non-zero on enforced gate violations.

Options:
  --check   Enforce all configured error gates (default; fails non-zero on violations)
  --json    Emit machine-readable JSON output (--format json)
  -h,--help Print this help message
EOF
}

sha256_file() {
    local target="$1"
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$target" | awk '{print $1}'
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$target" | awk '{print $1}'
    else
        echo "error: neither sha256sum nor shasum found on PATH" >&2
        exit 2
    fi
}

select_platform() {
    case "$(uname -sm)" in
        "Darwin arm64")
            ASSET="blood-fallow-macos-arm64"
            EXPECTED_SHA256="${SHA256_MACOS_ARM64}"
            ;;
        "Linux aarch64"|"Linux arm64")
            ASSET="blood-fallow-linux-arm64"
            EXPECTED_SHA256="${SHA256_LINUX_ARM64}"
            ;;
        "Linux x86_64")
            ASSET="blood-fallow-linux-x86_64"
            EXPECTED_SHA256="${SHA256_LINUX_X86_64}"
            ;;
        *)
            echo "error: unsupported platform '$(uname -sm)' for blood-fallow v${FALLOW_VERSION}" >&2
            exit 2
            ;;
    esac
}

verify_binary() {
    local path="$1"
    local actual
    actual="$(sha256_file "$path")"
    if [[ "$actual" != "$EXPECTED_SHA256" ]]; then
        echo "error: SHA-256 mismatch for ${path}: expected ${EXPECTED_SHA256}, got ${actual}" >&2
        return 1
    fi
    return 0
}

ensure_binary() {
    select_platform
    local cache_dir="${XDG_CACHE_HOME:-$HOME/.cache}/blood-fallow/v${FALLOW_VERSION}"
    local bin_path="${cache_dir}/${ASSET}"
    mkdir -p "${cache_dir}"

    if [[ -f "${bin_path}" ]]; then
        if ! verify_binary "${bin_path}"; then
            echo "error: cached binary failed checksum verification; remove ${bin_path} to redownload" >&2
            exit 2
        fi
        chmod +x "${bin_path}"
    else
        local url="https://github.com/${FALLOW_REPO}/releases/download/v${FALLOW_VERSION}/${ASSET}"
        TMP_DOWNLOAD="$(mktemp "${cache_dir}/${ASSET}.XXXXXX")"
        trap 'rm -f "${TMP_DOWNLOAD:-}"' EXIT
        curl -fsSL --proto '=https' --proto-redir '=https' --tlsv1.2 --retry 3 "${url}" -o "${TMP_DOWNLOAD}"
        verify_binary "${TMP_DOWNLOAD}"
        chmod +x "${TMP_DOWNLOAD}"
        mv -f "${TMP_DOWNLOAD}" "${bin_path}"
        TMP_DOWNLOAD=""
        trap - EXIT
    fi

    local found_version
    found_version="$("${bin_path}" --version)"
    if [[ "${found_version}" != "blood-fallow ${FALLOW_VERSION}" ]]; then
        echo "error: expected 'blood-fallow ${FALLOW_VERSION}', got '${found_version}'" >&2
        exit 2
    fi
    FALLOW_BIN="${bin_path}"
}

JSON_MODE=0
CHECK_MODE=0
PASSTHROUGH=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        -h|--help)
            usage
            exit 0
            ;;
        --json)
            JSON_MODE=1
            shift
            ;;
        --check)
            CHECK_MODE=1
            shift
            ;;
        --)
            shift
            while [[ $# -gt 0 ]]; do
                PASSTHROUGH+=("$1")
                shift
            done
            ;;
        *)
            PASSTHROUGH+=("$1")
            shift
            ;;
    esac
done

ensure_binary

CMD=("${FALLOW_BIN}" "--root" "${REPO_ROOT}")
if [[ "${JSON_MODE}" -eq 1 ]]; then
    CMD+=("--format" "json")
fi
if [[ "${CHECK_MODE}" -eq 1 ]]; then
    for arg in "${PASSTHROUGH[@]+"${PASSTHROUGH[@]}"}"; do
        if [[ "${arg}" == "--report-only" ]]; then
            echo "error: --check cannot be combined with --report-only" >&2
            exit 2
        fi
    done
fi
if [[ "${#PASSTHROUGH[@]}" -gt 0 ]]; then
    CMD+=("${PASSTHROUGH[@]}")
fi

exec "${CMD[@]}"
