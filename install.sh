#!/bin/bash
# Spotify search for Tessera: sets up (or updates) the Home Assistant side in one go.
#
# In the Terminal & SSH app of Home Assistant:
#
#   bash <(wget -qO- https://raw.githubusercontent.com/tbonesteakwithtartar/spotify-search/main/install.sh)
#
# What it does, each step only when needed (so running it again is an update):
#   1. checks that SpotifyPlus is installed (and says whether Sonos is there, for grouping speakers)
#   2. switches on packages in configuration.yaml (with a backup, undone if the check fails)
#   3. puts the package in packages/spotify_search.yaml (always the newest)
#   4. checks the configuration, and only then restarts Home Assistant
# Nothing to fill in: the scripts find your SpotifyPlus player and your Sonos speakers by themselves.

set -euo pipefail

REPO="${SPOTIFY_SEARCH_REPO:-https://raw.githubusercontent.com/tbonesteakwithtartar/spotify-search/main}"
HA="${HA_DIR:-/homeassistant}"
[ -d "$HA" ] || HA=/config
CONF="$HA/configuration.yaml"
PACKAGE="$HA/packages/spotify_search.yaml"
STAMP="$(date +%Y%m%d-%H%M%S)"

green() { printf '\033[32m%s\033[0m\n' "$*"; }
yellow() { printf '\033[33m%s\033[0m\n' "$*"; }
red() { printf '\033[31m%s\033[0m\n' "$*"; }
step() { printf '\n\033[1m%s\033[0m\n' "$*"; }
fail() { red "Stopped: $*"; exit 1; }

fetch() {  # fetch <url> <file>: to a temporary file first, so a failed download never leaves half a file
  local tmp="$2.download"
  if ! wget -q -O "$tmp" "$1"; then
    rm -f "$tmp"
    fail "could not download $1 (is Home Assistant online?)"
  fi
  [ -s "$tmp" ] || { rm -f "$tmp"; fail "$1 came back empty"; }
  mv "$tmp" "$2"
}

[ -f "$CONF" ] || fail "no configuration.yaml in $HA. Run this in the Terminal & SSH app of Home Assistant."
command -v ha >/dev/null || fail "the ha command is missing. Run this in the Terminal & SSH app of Home Assistant."

green "Spotify search: setting up Home Assistant in $HA"

# ---- 1. What it needs ---------------------------------------------------------------------------------------------
step "1/4 SpotifyPlus and Sonos"
if [ -d "$HA/custom_components/spotifyplus" ]; then
  green "SpotifyPlus is installed."
else
  red "SpotifyPlus is not installed."
  echo "Install it first: Settings, Marketplace, Add from link: thlucas1/homeassistantcomponent_spotifyplus,"
  echo "then Add integration, SpotifyPlus, with your Spotify Premium account. Then run this again."
  fail "SpotifyPlus is needed."
fi
if grep -qs '"domain": *"sonos"' "$HA/.storage/core.config_entries"; then
  green "Sonos is set up: the screens can group Sonos speakers."
else
  yellow "No Sonos integration found. Music still plays; grouping speakers needs it (Settings, Devices & services)."
fi

# ---- 2. Packages --------------------------------------------------------------------------------------------------
step "2/4 Packages in configuration.yaml"
mkdir -p "$HA/packages"
BACKUP="$CONF.spotify-search-$STAMP.bak"
CHANGED_CONF=0
if grep -qE '^[[:space:]]+packages:' "$CONF"; then
  if grep -qE '^[[:space:]]+packages:[[:space:]]*!include_dir_named[[:space:]]+packages[[:space:]]*(#.*)?$' "$CONF"; then
    green "Packages are on already."
  else
    red "configuration.yaml has packages in another form:"
    grep -nE '^[[:space:]]+packages:' "$CONF"
    fail "this needs 'packages: !include_dir_named packages' under homeassistant:. Change it by hand, then run this again."
  fi
elif grep -qE '^homeassistant:[[:space:]]*(#.*)?$' "$CONF"; then
  cp "$CONF" "$BACKUP"
  sed -i -E '0,/^homeassistant:[[:space:]]*(#.*)?$/s//&\n  packages: !include_dir_named packages/' "$CONF"
  CHANGED_CONF=1
  green "Added packages under your homeassistant: section."
elif grep -qE '^homeassistant:' "$CONF"; then
  red "configuration.yaml has homeassistant: in a form this script does not change:"
  grep -nE '^homeassistant:' "$CONF"
  fail "add 'packages: !include_dir_named packages' under it by hand, then run this again."
else
  cp "$CONF" "$BACKUP"
  printf '\nhomeassistant:\n  packages: !include_dir_named packages\n' >> "$CONF"
  CHANGED_CONF=1
  green "Switched packages on."
fi
[ "$CHANGED_CONF" = 1 ] && echo "(Your old configuration.yaml is kept as $(basename "$BACKUP").)"

# ---- 3. Package ---------------------------------------------------------------------------------------------------
step "3/4 The package"
PREVIOUS="$HA/packages/.spotify_search.yaml.previous"
rm -f "$PREVIOUS"
[ -f "$PACKAGE" ] && cp "$PACKAGE" "$PREVIOUS"
fetch "$REPO/homeassistant/spotify_search.yaml" "$PACKAGE"
green "packages/spotify_search.yaml: $(head -1 "$PACKAGE" | grep -oE 'version [0-9.]+' || echo newest)"

# ---- 4. Check, then restart ---------------------------------------------------------------------------------------
step "4/4 Checking the configuration (a minute or two)..."
if ! ha core check; then
  red "Home Assistant does not accept the configuration."
  if [ "$CHANGED_CONF" = 1 ]; then
    cp "$BACKUP" "$CONF"
    yellow "configuration.yaml is put back as it was."
  fi
  if [ -f "$PREVIOUS" ]; then
    cp "$PREVIOUS" "$PACKAGE"
    yellow "The previous package is put back."
  else
    rm -f "$PACKAGE"
    yellow "The package is taken out again."
  fi
  fail "nothing restarted. Send the lines above to whoever helps you, or open an issue on the repository."
fi
green "The configuration is fine. Restarting Home Assistant..."
ha core restart >/dev/null
rm -f "$PREVIOUS"

step "Done on the Home Assistant side."
cat <<'EOF'
Left to do, once per screen, in Tessera:
  1. Plugins, Add with a link: https://github.com/tbonesteakwithtartar/spotify-search
  2. Add it to the screen and Install (a build of a few minutes).
  3. Make sure the screen may perform Home Assistant actions:
     Settings, Devices & services, ESPHome, the screen, Configure, "Allow the device to perform Home Assistant actions".
  4. Layout: add the tile "Spotify search" and choose your SpotifyPlus player for it. Save & send.
Test it here first if you like: Developer tools, Actions, script.spotify_search_find with q: radiohead.
EOF
