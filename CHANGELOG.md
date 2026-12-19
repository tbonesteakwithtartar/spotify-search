# Changelog

## 0.2.2

- Search, play and the pin picker work when the tile is set to the Sonos speaker instead of the SpotifyPlus player: the scripts now always use a SpotifyPlus player.

## 0.2.1

- Speakers: the speakers you chose stay ticked, also when Home Assistant can't tell which Sonos plays (they are kept in `sensor.spotify_search_speakers`).
- A star key next to Search on a tile with pins opens the pin picker, so filled pins can be changed too.
- When a search or the pin picker fails, the screen shows what Home Assistant said, instead of a guess.

## 0.2.0

- The card has no Home page any more. A tap on the tile opens the search; with nothing typed it shows Speakers, Edit pins and your recent searches. Back closes the card.
- An empty pin place on the tile opens the pin picker for that place.
- Songs play again: the play script now names the device (the Sonos that is playing, else SpotifyPlus's default device).
- Speakers: the Sonos that plays is ticked again after Done (it was matched on the Spotify source name, which a Sonos reports as "Spotify Connect").
- The pin picker says when Spotify didn't answer, instead of showing an empty list.

## 0.1.1 - 2026-12-18
- Fix: the build on the ESP32 stopped at the speakers page (a size LVGL gives as a long).

## 0.1.0 - 2026-12-18
- First version: live search of songs, artists, albums and playlists with covers, on a card as wide as the screen.
- A song tapped: Artist mix (the song, then more of the same artist), Just this song, or Add to queue; Go to album.
- Albums, artists and your own playlists open with Play, Shuffle and (an album) Queue.
- Four pins on Home and on a tall tile, picked from your Spotify library on the screen, the same on every screen.
- Speakers: tick Sonos speakers to play as one group, each with its own volume and a volume for all; move the music to
  another Spotify Connect speaker.
- The tile: what plays with its cover, play or pause, next, and Search.
- Settings: how long live search waits after a key, and whether explicit songs show.
