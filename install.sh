#!/usr/bin/env bash
#
# Install or update h. Safe to run again.
#   curl -fsSL https://raw.githubusercontent.com/PhilippOesch/herdr-layouts/main/install.sh | bash
#
set -euo pipefail

REPO_URL="https://github.com/PhilippOesch/herdr-layouts.git"
DIR="${XDG_DATA_HOME:-$HOME/.local/share}/herdr-layouts"
BIN="$HOME/.local/bin"
CONFIG="${XDG_CONFIG_HOME:-$HOME/.config}/herdr/layouts.yaml"

command -v git >/dev/null || { echo "install.sh: git is required" >&2; exit 1; }

if [[ -d "$DIR/.git" ]]; then
  echo "Updating $DIR"
  git -C "$DIR" pull --ff-only
else
  echo "Cloning into $DIR"
  git clone -q "$REPO_URL" "$DIR"
fi

mkdir -p "$BIN"
ln -sfn "$DIR/h" "$BIN/h"
echo "Linked $BIN/h"

if [[ -e "$CONFIG" ]]; then
  echo "Kept existing $CONFIG"
else
  mkdir -p "$(dirname "$CONFIG")"
  cp "$DIR/layouts.example.yaml" "$CONFIG"
  echo "Created $CONFIG from layouts.example.yaml"
fi

missing=()
command -v herdr >/dev/null || missing+=("herdr")
command -v jq >/dev/null || missing+=("jq")
if ! command -v yq >/dev/null; then
  missing+=("yq (mikefarah v4)")
elif ! yq --version 2>&1 | grep -q 'mikefarah'; then
  echo "Warning: yq on PATH is not mikefarah yq v4. Install it: https://github.com/mikefarah/yq#install" >&2
fi
if (( ${#missing[@]} )); then
  echo "Warning: missing dependencies: ${missing[*]}" >&2
  echo "  e.g. brew install jq yq   (herdr: see its install docs)" >&2
fi
command -v fzf >/dev/null || echo "Note: fzf is optional; without it h shows a numbered list."

case ":$PATH:" in
  *":$BIN:"*) ;;
  *) echo "Warning: $BIN is not on PATH. Add to your shell rc:" >&2
     echo "  export PATH=\"\$HOME/.local/bin:\$PATH\"" >&2 ;;
esac

echo "Done. Run: h -h"
