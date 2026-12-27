#!/usr/bin/env bash
# Usage: scripts/extract_iso.sh <path-to-The-Lord-of-the-Rings-The-Return-of-the-King-USA.iso>
# Extracts the disc into game/ (the runtime mounts cdrom0: on the ELF's directory).
source "$(dirname "$0")/common.sh"
ISO="${1:-}"
[ -f "$ISO" ] || { echo "usage: $0 <iso>"; exit 1; }
mkdir -p "$GAME_DIR"
bsdtar -xf "$ISO" -C "$GAME_DIR"
chmod -R u+w "$GAME_DIR"
[ -f "$ELF" ] || { echo "ELF not found after extraction: $ELF (is this the NTSC-U SLUS-20770 disc?)"; exit 1; }
echo "Extracted to $GAME_DIR"
# The port is built against this disc's executable only.
want=631e9d493094f78132704ef417b7a2115d2aaced
have=$(sha1sum "$ELF" | cut -d' ' -f1)
[ "$have" = "$want" ] || echo "warning: $ELF SHA-1 is $have, expected $want (another disc version?)"
