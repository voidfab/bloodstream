#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
INSTALL_DIR="${HOME}/Applications"
SKIP_BUILD=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --install-dir)
            if [[ $# -lt 2 ]]; then
                echo "error: missing value after --install-dir" >&2
                exit 2
            fi
            INSTALL_DIR="$2"
            shift 2
            ;;
        --skip-build)
            SKIP_BUILD=1
            shift
            ;;
        -h|--help)
            echo "Usage: $(basename "$0") [--install-dir <path>] [--skip-build]"
            exit 0
            ;;
        *)
            echo "error: unknown option: $1" >&2
            exit 2
            ;;
    esac
done

export PATH="${HOME}/.blood/bin:${PATH}"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/spatial-console-bundle.XXXXXX")"
trap 'rm -rf "${WORK_DIR}"' EXIT

BUILD_BIN="${REPO_ROOT}/out/SpatialConsole"
if [[ "${SKIP_BUILD}" -eq 0 ]]; then
    mkdir -p "$(dirname "${BUILD_BIN}")"
    (cd "${REPO_ROOT}" && blood build --release "examples/bs_spatial_console_native" -o "${BUILD_BIN}")
elif [[ ! -x "${BUILD_BIN}" ]]; then
    echo "error: --skip-build specified but binary not found at ${BUILD_BIN}" >&2
    exit 1
fi

OTOOL_OUT="$(otool -L "${BUILD_BIN}")"
echo "${OTOOL_OUT}" | tail -n +2 | while IFS= read -r line; do
    lib_path="$(echo "${line}" | awk '{print $1}')"
    if [[ -z "${lib_path}" ]]; then
        continue
    fi
    case "${lib_path}" in
        /System/Library/*|/usr/lib/*) ;;
        *)
            echo "error: non-system dynamic library dependency detected: ${lib_path}" >&2
            exit 1
            ;;
    esac
done

ICON_PNG="${WORK_DIR}/AppIcon.png"
ICONSET_DIR="${WORK_DIR}/AppIcon.iconset"
ICON_ICNS="${WORK_DIR}/AppIcon.icns"
mkdir -p "${ICONSET_DIR}"

python3 - "${ICON_PNG}" <<'PY'
import math, struct, sys, zlib

out_path = sys.argv[1]
size = 1024

def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

rows = bytearray()
cx = cy = size * 0.5
radius = 216.0
for y in range(size):
    rows.append(0)
    ny = (y - cy) / (size * 0.5)
    for x in range(size):
        nx = (x - cx) / (size * 0.5)
        # Rounded square mask (squircle-like macOS icon silhouette inside slight inset).
        pad = 64.0
        qx = abs(x - cx) - (size * 0.5 - pad - radius)
        qy = abs(y - cy) - (size * 0.5 - pad - radius)
        sd = math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius
        if sd > 1.5:
            rows.extend((0, 0, 0, 0))
            continue
        alpha = int(max(0.0, min(1.0, (1.5 - sd) / 2.0)) * 255)
        # Obsidian base with subtle warm radial glow.
        d = math.hypot(nx, ny * 1.15)
        glow = math.exp(-d * d * 2.6)
        r = 7.0 + glow * 28.0
        g = 8.0 + glow * 14.0
        b = 10.0 + glow * 10.0
        # Subtle outer hairline rim.
        if -12.0 < sd <= -6.0:
            r = 52.0; g = 60.0; b = 70.0
        # Stylized 3-panel curved console arc motif in crisp amber + ink.
        ax = x / size
        ay = y / size
        # Perspective curved arc bands (left, center primary, right).
        def in_panel(px0, px1, py0, py1, skew=0.0):
            if ax < px0 or ax > px1:
                return (False, False)
            t = (ax - px0) / (px1 - px0)
            mid = (t - 0.5)
            y_top = py0 + skew * (mid if skew >= 0 else -mid)
            y_bot = py1 - skew * (mid if skew >= 0 else -mid)
            if ay < y_top or ay > y_bot:
                return (False, False)
            edge = (ax - px0 < 0.012) or (px1 - ax < 0.012) or (ay - y_top < 0.012) or (y_bot - ay < 0.012)
            return (True, edge)

        hit_c, edge_c = in_panel(0.28, 0.72, 0.25, 0.67, 0.0)
        hit_l, edge_l = in_panel(0.11, 0.25, 0.29, 0.63, -0.05)
        hit_r, edge_r = in_panel(0.75, 0.89, 0.29, 0.63, -0.05)
        if hit_c:
            r, g, b = (18.0, 22.0, 26.0)
            if edge_c:
                r, g, b = (255.0, 113.0, 61.0)
            elif 0.29 <= ay <= 0.32 and 0.31 <= ax <= 0.69:
                r, g, b = (232.0, 234.0, 237.0)
            elif abs((ay - 0.49) - (ax - 0.5) * 0.42) < 0.008 or abs((ay - 0.49) + (ax - 0.5) * 0.42) < 0.008:
                if 0.34 <= ax <= 0.66 and 0.36 <= ay <= 0.62:
                    r, g, b = (66.0, 186.0, 232.0)
            if math.hypot(ax - 0.5, ay - 0.49) < 0.036:
                r, g, b = (255.0, 113.0, 61.0)
        elif hit_l or hit_r:
            r, g, b = (15.0, 18.0, 21.0)
            if edge_l or edge_r:
                r, g, b = (92.0, 102.0, 116.0)
            elif abs(ay - 0.46) < 0.012:
                r, g, b = (255.0, 113.0, 61.0)
        # Bottom navigation dock bar silhouette.
        if 0.16 <= ax <= 0.84 and 0.74 <= ay <= 0.80:
            r, g, b = (18.0, 21.0, 25.0)
            if ay <= 0.748:
                r, g, b = (66.0, 76.0, 88.0)
            elif 0.20 <= ax <= 0.28 and 0.785 <= ay <= 0.796:
                r, g, b = (255.0, 113.0, 61.0)
            elif 0.76 <= ax <= 0.80 and 0.758 <= ay <= 0.782:
                r, g, b = (72.0, 214.0, 140.0)
        rows.extend((int(min(255, r)), int(min(255, g)), int(min(255, b)), alpha))

ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b"")
with open(out_path, "wb") as f:
    f.write(png)
PY

for sz in 16 32 128 256 512; do
    sips -z "${sz}" "${sz}" "${ICON_PNG}" --out "${ICONSET_DIR}/icon_${sz}x${sz}.png" >/dev/null
    dbl=$((sz * 2))
    sips -z "${dbl}" "${dbl}" "${ICON_PNG}" --out "${ICONSET_DIR}/icon_${sz}x${sz}@2x.png" >/dev/null
done
iconutil -c icns "${ICONSET_DIR}" -o "${ICON_ICNS}"

mkdir -p "${INSTALL_DIR}"
STAGE_APP="${WORK_DIR}/Spatial Console.app"
DEST_APP="${INSTALL_DIR}/Spatial Console.app"
mkdir -p "${STAGE_APP}/Contents/MacOS" "${STAGE_APP}/Contents/Resources"

cp "${BUILD_BIN}" "${STAGE_APP}/Contents/MacOS/SpatialConsole"
chmod 755 "${STAGE_APP}/Contents/MacOS/SpatialConsole"
cp "${ICON_ICNS}" "${STAGE_APP}/Contents/Resources/AppIcon.icns"

cat > "${STAGE_APP}/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key>
    <string>Spatial Console</string>
    <key>CFBundleDisplayName</key>
    <string>Spatial Console</string>
    <key>CFBundleIdentifier</key>
    <string>dev.voidfab.spatial-console</string>
    <key>CFBundleExecutable</key>
    <string>SpatialConsole</string>
    <key>CFBundleIconFile</key>
    <string>AppIcon</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>0.60.1</string>
    <key>CFBundleVersion</key>
    <string>100</string>
    <key>NSHighResolutionCapable</key>
    <true/>
    <key>LSMinimumSystemVersion</key>
    <string>14.0</string>
    <key>LSApplicationCategoryType</key>
    <string>public.app-category.utilities</string>
</dict>
</plist>
PLIST

codesign --force --deep --sign - "${STAGE_APP}"
codesign --verify --deep --strict "${STAGE_APP}"

rm -rf "${DEST_APP}"
mv "${STAGE_APP}" "${DEST_APP}"
codesign --verify --deep --strict "${DEST_APP}"
echo "bundled: ${DEST_APP}"
