# Spotify search for Tessera (version 0.1.1)

> Needs a Spotify **Premium** account and the **SpotifyPlus** integration in Home Assistant. One script in the
> terminal sets up the rest.

Search Spotify on a Tessera screen and play what you find, through SpotifyPlus in your own Home Assistant.

- **Live search**: results with covers come up while you type, after a short pause (0.3, 0.6 or 1 second, in the
  settings). Done puts the keyboard away and shows all results, by kind: All, Songs, Albums, Artists, Playlists, ten
  at a time with **More**.
- **A song tapped** gives three choices: **Artist mix** (the song, then about nine more songs of the same artist),
  **Just this song**, or **Add to queue**. And **Go to album** or **Other speaker**.
- **Albums, artists and playlists** open with their cover, **Play**, **Shuffle** and (an album) **Queue**, and their
  songs or albums. Spotify only shows the songs of your own playlists; others still play and shuffle.
- **Four pins** on a tall tile: tap one to play it, tap an empty place, the star key next to Search, or **Edit pins** in the search to pick from your Spotify library
  (playlists, saved albums, followed artists, Liked songs). They are kept in Home Assistant, so every screen shows the
  same four.
- **Speakers**: tick Sonos speakers to play as one group, each with its own volume (minus and plus) and a volume for
  all of them; or move the music to another Spotify Connect speaker, such as your phone.
- **The tile**: what plays with its cover, play or pause, next, and **Search**. A tile of three rows or more also shows
  the four pins.
- **Recent searches** under the search field, one tap to search again. A tap on the tile opens the search straight away.

## Set up

You need, in Home Assistant:

1. **SpotifyPlus** with your Spotify Premium account (Settings, Marketplace, Add from link:
   `thlucas1/homeassistantcomponent_spotifyplus`, then Add integration, SpotifyPlus). Set its **Default Player Device**
   (Configure) to the speaker music should play on when nothing plays.
2. For grouping speakers: the **Sonos** integration (Settings, Devices & services). Without it everything else works.

Then, in the **Terminal & SSH** app, paste this one line:

    bash <(wget -qO- https://raw.githubusercontent.com/tbonesteakwithtartar/spotify-search/main/install.sh)

It checks that SpotifyPlus is there, switches on packages in `configuration.yaml` when they are not (with a backup),
puts `packages/spotify_search.yaml` in place, checks the configuration and only then restarts Home Assistant. A check
that fails puts everything back and restarts nothing. There is nothing to fill in: the scripts find your SpotifyPlus
player and your Sonos speakers by themselves. Running it again later is an update.

Then on each screen, in Tessera:

1. Plugins, **Add with a link**: `https://github.com/tbonesteakwithtartar/spotify-search`.
2. Add it to the screen and Install (a build of a few minutes).
3. The screen must be allowed to perform Home Assistant actions: Settings, Devices & services, ESPHome, the screen,
   Configure, **Allow the device to perform Home Assistant actions** (on already if your other tiles switch things).
4. Layout: add the tile **Spotify search**, choose your SpotifyPlus player for it (`media_player.spotifyplus_...`), and
   Save & send.

### Test Home Assistant first

Developer tools, Actions, `script.spotify_search_find` with `q: radiohead`, and **Perform action** with the response
shown: you get a list `r` of rows. `script.spotify_search_speakers` lists your Sonos speakers under `s`.

## How it works

```
screen --typing--> (pause) --> script.spotify_search_find  --> SpotifyPlus search --> rows back to the screen
screen --tap-----> script.spotify_search_play (mix: the song, then search artist:"..." and queue nine)
screen --pins----> script.spotify_search_pin --> event --> sensor.spotify_search_pinned (kept through a restart)
screen --speakers> script.spotify_search_speaker --> Spotify to the first Sonos, then media_player.join the others
```

The screen never talks to Spotify itself: Home Assistant does, with SpotifyPlus, and hands back a small answer (a
Tessera screen takes about 3 KB per answer). The covers come from Spotify's picture host, fetched by the Tessera app.

## Limits

- Spotify's Web API for personal apps gives at most 10 results per kind per question, has no song radio and no
  recommendations any more (since 2024), and hides the songs of playlists you do not own (since 2026). Artist mix is
  this plugin's stand-in for a song radio.
- Grouping works for Sonos speakers only; other Spotify Connect speakers play one at a time.
- Live search asks Spotify about once per pause in typing; a longer pause in the settings asks less often.

## Privacy

What you search, play and pin goes from the screen to your own Home Assistant, and from there through SpotifyPlus to
Spotify, as the Spotify app would send it. The covers are fetched from Spotify's picture host (`i.scdn.co`) by the
Tessera app in Home Assistant, by the id of the picture alone. Nothing goes anywhere else, and nothing is kept outside
Home Assistant (the pins in `sensor.spotify_search_pinned`; recent searches only on the screen, until it restarts).

## If something does not work

| What you see | Why, and what to do |
|---|---|
| "Choose your SpotifyPlus player" | The tile has no player yet: Layout, the tile, choose `media_player.spotifyplus_...`. |
| "Could not search" | The package is not loaded (run install.sh again), or SpotifyPlus is not signed in. Try the test above. |
| "Not sent: may the screen perform actions?" | Step 3 of the screen's set up. |
| Nothing plays after a tap | Nothing was playing and SpotifyPlus has no Default Player Device: set one (Configure). |
| No Sonos speakers listed | The Sonos integration is not set up, or the speakers are unavailable. |
| The speaker list lacks your phone | Spotify lists a phone only while its Spotify app is open. |

## Files

```
install.sh                                   sets up Home Assistant in one go
tessera-plugin.yaml  plugin.yaml             the plugin: Tessera reads it from this repository
components/spotify_search/                   __init__.py, spotify_search.cpp/.h
homeassistant/spotify_search.yaml            -> /homeassistant/packages/ (do not edit)
translations/en.json nl.json  preview.yaml   the words, and the editor's preview
```
