#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/select/select.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/smart_display/plugin_api.h"

namespace esphome {
namespace spotify_search {

constexpr int MAX_ROWS = 30;      // results kept: three pages of ten
constexpr int DETAIL_ROWS = 30;   // songs of an album or playlist, albums of an artist
constexpr int LIBRARY_ROWS = 30;  // your playlists, albums or artists, to pin
constexpr int PINS = 4;
constexpr int RECENT = 6;
constexpr int SONOS = 8;
constexpr int OTHERS = 6;
constexpr size_t DRAFT = 64;

// One thing Spotify knows: k is t (a song), a (an album), r (an artist), p (a playlist) or l (Liked songs).
struct Item {
  char k;
  bool explicit_;
  uint16_t seconds;
  char title[52];
  char sub[52];
  char id[44];
  char album[44];  // a song's album, for Go to album
  char cover[48];  // the id of its picture at i.scdn.co, "" for none
};

struct Sonos {
  char entity[52];
  char name[32];
  int volume;    // 0 to 100
  bool grouped;  // plays in the group now
  bool chosen;   // ticked on the speakers page
};

struct Other {
  char name[32];
  bool active;
};

// Where a question to Home Assistant stands.
enum Ask : uint8_t { IDLE, ASKING, DONE, FAILED };

// What the screen knows: one store, shared by the tile and the card.
struct Store : public tessera::InPsram {
  // What plays, from the tile's player.
  char player[64]{};
  char state[16]{};
  char title[52]{};
  char artist[52]{};
  char album[52]{};
  char source[32]{};
  int volume{-1};
  int tile{-1};
  bool have_player{false};

  Item pins[PINS]{};
  bool pins_known{false};

  char recent[RECENT][DRAFT]{};

  // The search: what was typed, the kind (0 all, 1 songs, 2 albums, 3 artists, 4 playlists), the rows.
  char draft[DRAFT + 1]{};
  char shown_query[DRAFT + 1]{};  // the words the rows are for
  uint8_t kind{0};
  uint8_t shown_kind{0};
  Item rows[MAX_ROWS]{};
  int row_count{0};
  bool more{false};
  Ask search{IDLE};

  // An album, a playlist or an artist that is open.
  Item head{};
  Item detail[DETAIL_ROWS]{};
  int detail_count{0};
  bool detail_more{false};
  bool detail_hidden{false};  // Spotify gave no songs (someone else's playlist)
  Ask opening{IDLE};

  // Your library, to pin: 0 playlists, 1 albums, 2 artists, 3 Liked songs.
  uint8_t library_kind{0};
  Item library[LIBRARY_ROWS]{};
  int library_count{0};
  bool library_more{false};
  Ask library_ask{IDLE};

  Sonos sonos[SONOS]{};
  int sonos_count{0};
  Other others[OTHERS]{};
  int other_count{0};
  char current[32]{};  // the speaker Spotify plays on now
  int player_volume{-1};
  Ask speakers{IDLE};

  // A word at the bottom for a moment: "Playing", "Added to the queue".
  char note[64]{};
  char error[96]{};  // what Home Assistant said when it last refused
  uint32_t note_until{0};

  uint8_t open_view{0};  // the view the card opens on
  uint8_t open_slot{0};  // and the place it picks for, on the pins
};

class SpotifySearch : public Component, public tessera::Plugin {
 public:
  void setup() override;
  float get_setup_priority() const override { return setup_priority::LATE; }
  void on_ready() override;
  void on_interval(uint32_t now_ms) override;
  void on_message(JsonObjectConst message) override;
  bool settings(tessera::SettingsPage &page) override;

  void set_pause(select::Select *s) { pause_ = s; }
  void set_explicit(switch_::Switch *s) { explicit_ = s; }

  Store &store() { return *store_; }

  // The search runs this long after the last key, in milliseconds.
  uint32_t pause_ms() const;
  int pause_choice() const;  // 0 (0.3 s), 1 (0.6 s), 2 (1 s)
  void set_pause_choice(int index);
  bool show_explicit() const { return explicit_ == nullptr || explicit_->state; }
  void set_show_explicit(bool on);

  // What was typed changed: search again after the pause (or at once).
  void typed(bool now = false);
  // The next ten rows of the search.
  void search_more();
  void open_item(const Item &item, int offset = 0);
  void ask_library(uint8_t kind, int offset = 0);
  void ask_pins();
  void ask_speakers();

  // Play something; `how`: track, mix, queue, context, shuffle, queue_album, liked.
  void play(const Item &item, const char *how);
  void pin(int slot, const Item *item);
  void group_speakers();
  void play_on_other(const char *name);
  void all_volume(int step);
  void speaker_volume(int index, int step);
  void say(const std::string &words, uint32_t ms = 3000);
  void remember_recent(const char *words);
  void clear_recent();

 private:
  enum What : uint8_t { NOTHING, FIND, FIND_MORE, OPEN, OPEN_MORE, LIBRARY, LIBRARY_MORE, PINS_ASK, SPEAKERS_ASK };
  struct Pending {
    uint32_t re;
    What what;
  };
  static constexpr int PENDING = 6;
  void remember(uint32_t re, What what);
  bool send(const char *script, JsonDocument &data, What what);
  void send_search(int offset, bool more);

  Store *store_{nullptr};
  select::Select *pause_{nullptr};
  switch_::Switch *explicit_{nullptr};
  Pending pending_[PENDING]{};
  uint32_t next_pending_{0};
  bool ready_{false};
  uint32_t ready_at_{0};
  uint32_t pins_at_{0};
  // Live search: the search waits for the finger to rest, and one is on its way at a time.
  uint32_t due_at_{0};
  bool due_{false};
  bool in_flight_{false};
  uint32_t sent_at_{0};
  char sent_query_[DRAFT + 1]{};
  uint8_t sent_kind_{0};
  uint32_t speakers_again_at_{0};
};

}  // namespace spotify_search
}  // namespace esphome
