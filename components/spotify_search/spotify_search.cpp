#include "spotify_search.h"
#include "esphome/core/application.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <strings.h>

namespace esphome {
namespace spotify_search {

using tessera::Font;
using tessera::Tone;
namespace tui = tessera::ui;

static const char *const FIND_SCRIPT = "script.spotify_search_find";
static const char *const OPEN_SCRIPT = "script.spotify_search_open";
static const char *const LIBRARY_SCRIPT = "script.spotify_search_library";
static const char *const PINS_SCRIPT = "script.spotify_search_pins";
static const char *const SPEAKERS = "script.spotify_search_speakers";
static const char *const PLAY = "script.spotify_search_play";
static const char *const PIN = "script.spotify_search_pin";
static const char *const SPEAKER = "script.spotify_search_speaker";
static const char *const COVERS = "https://i.scdn.co/image/";
static const char *const KINDS[5] = {"all", "track", "album", "artist", "playlist"};
static const char *const LIBRARY_KINDS[3] = {"playlists", "albums", "artists"};
static constexpr uint32_t PINS_EVERY_MS = 10 * 60 * 1000;
static constexpr uint32_t ANSWER_WAIT_MS = 10000;

// Icons of Tessera's set.
static constexpr uint32_t ICON_PLAY = 0xF040A;
static constexpr uint32_t ICON_PAUSE = 0xF03E4;
static constexpr uint32_t ICON_NEXT = 0xF04AD;
static constexpr uint32_t ICON_PREVIOUS = 0xF04AE;
static constexpr uint32_t ICON_SPEAKER = 0xF04C3;
static constexpr uint32_t ICON_SPEAKERS = 0xF0D38;
static constexpr uint32_t ICON_SHUFFLE = 0xF049F;
static constexpr uint32_t ICON_MUSIC = 0xF075A;
static constexpr uint32_t ICON_NOTE = 0xF0387;
static constexpr uint32_t ICON_ARTIST = 0xF0803;
static constexpr uint32_t ICON_ALBUM = 0xF0025;
static constexpr uint32_t ICON_PLAYLIST = 0xF0CB8;
static constexpr uint32_t ICON_HEART = 0xF02D1;
static constexpr uint32_t ICON_RADIO = 0xF0439;
static constexpr uint32_t ICON_QUEUE = 0xF0411;
static constexpr uint32_t ICON_CHECK = 0xF012C;
static constexpr uint32_t ICON_CLOSE = 0xF0156;
static constexpr uint32_t ICON_PLUS = 0xF0415;
static constexpr uint32_t ICON_MINUS = 0xF0374;
static constexpr uint32_t ICON_UP = 0xF0143;
static constexpr uint32_t ICON_DOWN = 0xF0140;

// ---- Small helpers -----------------------------------------------------------------------------------------------

// Copies a text into a fixed place, and never cuts a character in half.
template <size_t N> static void copy(char (&to)[N], const std::string &from) {
  size_t n = from.size() < N - 1 ? from.size() : N - 1;
  if (n < from.size()) {
    while (n > 0 && (static_cast<unsigned char>(from[n]) & 0xC0) == 0x80)
      n--;
  }
  memcpy(to, from.data(), n);
  to[n] = 0;
}

// Home Assistant may hand a template's result over as a number or as a text.
static std::string as_text(JsonVariantConst value) {
  if (value.isNull())
    return "";
  if (value.is<const char *>())
    return value.as<const char *>();
  std::string out;
  serializeJson(value, out);
  if (out.size() >= 2 && out.front() == '"' && out.back() == '"')
    out = out.substr(1, out.size() - 2);
  return out;
}

static long as_number(JsonVariantConst value) {
  if (value.is<long>())
    return value.as<long>();
  if (value.is<double>())
    return static_cast<long>(value.as<double>());
  return strtol(as_text(value).c_str(), nullptr, 10);
}

static std::string trimmed(const char *text) {
  std::string s = text;
  while (!s.empty() && s.back() == ' ')
    s.pop_back();
  size_t start = 0;
  while (start < s.size() && s[start] == ' ')
    start++;
  return s.substr(start);
}

static void read_item(JsonVariantConst value, Item &it) {
  memset(&it, 0, sizeof it);
  JsonObjectConst o = value.as<JsonObjectConst>();
  if (o.isNull())
    return;
  const std::string k = as_text(o["k"]);
  it.k = k.empty() ? 't' : k[0];
  copy(it.title, as_text(o["t"]));
  copy(it.sub, as_text(o["s"]));
  copy(it.id, as_text(o["u"]));
  copy(it.album, as_text(o["b"]));
  copy(it.cover, as_text(o["i"]));
  const long d = as_number(o["d"]);
  it.seconds = static_cast<uint16_t>(std::max(0L, std::min(d, 65535L)));
  it.explicit_ = as_number(o["e"]) != 0;
}

static std::string cover_url(const Item &it) {
  if (!it.cover[0])
    return "";
  return std::string(COVERS) + it.cover;
}

static std::string duration(uint16_t seconds) {
  if (seconds == 0)
    return "";
  char out[12];
  snprintf(out, sizeof out, "%u:%02u", seconds / 60, seconds % 60);
  return out;
}

static uint32_t icon_of(char k) {
  switch (k) {
    case 'a':
      return ICON_ALBUM;
    case 'r':
      return ICON_ARTIST;
    case 'p':
      return ICON_PLAYLIST;
    case 'l':
      return ICON_HEART;
    default:
      return ICON_NOTE;
  }
}

// The object of an answer that holds `key`: Home Assistant hands a script's response over as it is, or wrapped
// ({"response": {...}}).
static JsonObjectConst answer_with(JsonObjectConst result, const char *key) {
  if (result.isNull())
    return result;
  if (!result[key].isNull())
    return result;
  for (JsonPairConst pair : result) {
    JsonObjectConst inner = pair.value().as<JsonObjectConst>();
    if (inner.isNull())
      continue;
    if (!inner[key].isNull())
      return inner;
    JsonObjectConst deeper = inner["response"];
    if (!deeper.isNull() && !deeper[key].isNull())
      return deeper;
  }
  return JsonObjectConst();
}

static void read_player(Store &s, JsonObjectConst data) {
  if (data.isNull() || data["state"].isNull())
    return;
  s.have_player = true;
  copy(s.state, as_text(data["state"]));
  JsonObjectConst a = data["attributes"];
  copy(s.title, as_text(a["media_title"]));
  copy(s.artist, as_text(a["media_artist"]));
  copy(s.album, as_text(a["media_album_name"]));
  copy(s.source, as_text(a["source"]));
  if (!a["volume_level"].isNull())
    s.volume = static_cast<int>(a["volume_level"].as<float>() * 100.0f + 0.5f);
}

// Between two parts of a line: a middle dot where the screen's font has one.
static std::string sep() {
  static int has = -1;
  if (has < 0)
    has = tui::covers("·", Font::BODY) ? 1 : 0;
  return has ? " · " : " - ";
}

static bool is_playing(const Store &s) { return strcmp(s.state, "playing") == 0; }
static bool is_off(const Store &s) { return !s.have_player || strcmp(s.state, "off") == 0 || !s.state[0]; }

// ---- The look ----------------------------------------------------------------------------------------------------
// The same as Intranet chat: every surface is the screen's ink laid thinly over the card, or a role at full strength,
// so a see-through look reads too.

namespace shade {
constexpr lv_opa_t TRACK = 26;    // a groove, a function key, a chip
constexpr lv_opa_t SEGMENT = 72;  // the chosen segment, the chosen place
constexpr lv_opa_t LINE = 46;     // a hairline
constexpr lv_opa_t TRAY = 12;     // under the keyboard
constexpr lv_opa_t KEY = 60;      // a letter key
constexpr lv_opa_t FIELD = 20;    // the search field
constexpr lv_opa_t ROW = 14;      // a pin, the now playing bar
}  // namespace shade

static void tint(lv_obj_t *o, theme::Role role, lv_opa_t opa, Tone tone = Tone::NORMAL) {
  tui::set_fill(o, tone, role);
  lv_obj_set_style_bg_opa(o, opa, 0);
  lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_NONE, 0);
}

static void bare(lv_obj_t *o) { lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); }

static void edge(lv_obj_t *o, int width, lv_opa_t opa, lv_border_side_t side, theme::Role role) {
  lv_obj_set_style_border_width(o, width, 0);
  lv_obj_set_style_border_color(o, tui::color(role), 0);
  lv_obj_set_style_border_opa(o, opa, 0);
  lv_obj_set_style_border_side(o, side, 0);
}

static void round(lv_obj_t *o) { lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0); }

static void visible(lv_obj_t *o, bool on) {
  if (o == nullptr)
    return;
  if (on)
    lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  else
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

enum Paint : uint8_t {
  ROLE,      // a role's fill
  PLAIN,     // nothing: a row, a key that is only words
  TRACK,     // a function key, a chip, a segment not chosen
  SEGMENT,   // the chosen segment
  LINE,      // a hairline
  FIELD,     // the search field: outlined
  BLUE,      // the accent: Done, Play, a ticked box
  GOOD,      // the green of a speaker that plays
  TRAY,      // under the keyboard
  KEYCAP,    // a letter
  FUNCTION,  // 123, shift, delete
  SOFT,      // a pin, the now playing bar
  OUTLINE,   // a box not ticked, a ring not chosen
};

// Every block and label a view makes, so a change of look paints them again, and so a view shows only its own.
class Canvas {
 public:
  explicit Canvas(SpotifySearch *plugin) : plugin_(plugin) {}

 protected:
  struct Part {
    lv_obj_t *obj;
    uint16_t views;
    theme::Role role;
    Paint paint;
    bool is_block;
  };
  struct Button {
    int x, y, w, h;
    uint16_t views;
    uint8_t action;
    int index;
    lv_obj_t *block;  // a hidden block takes no tap
    lv_obj_t *label;  // its words, shown and hidden with it
  };

  void metrics() {
    gap_ = tui::mm(1);
    pad_ = std::max(2, gap_ * 3 / 2);
    edge_ = std::max(1, tui::px(1));
    body_h_ = tui::line_height(Font::BODY);
    title_h_ = tui::line_height(Font::TITLE);
    key_line_ = tui::line_height(Font::BODY_LARGE);
    icon_h_ = tui::line_height(Font::ICON_SMALL);
    bar_h_ = std::max(tui::mm(8), key_line_ + gap_ * 2);
    compact_ = !tui::large();
  }

  void apply(const Part &p) {
    if (!p.is_block) {
      tui::set_color(p.obj, p.role);
      return;
    }
    lv_obj_t *o = p.obj;
    int border = 0;
    lv_border_side_t side = LV_BORDER_SIDE_FULL;
    theme::Role line_role = theme::INK;
    lv_opa_t line = shade::LINE;
    switch (p.paint) {
      case ROLE:
        tint(o, p.role, LV_OPA_COVER);
        break;
      case PLAIN:
        bare(o);
        break;
      case TRACK:
        tint(o, theme::INK, shade::TRACK);
        break;
      case SEGMENT:
        tint(o, theme::INK, shade::SEGMENT);
        break;
      case LINE:
        tint(o, theme::INK, shade::LINE);
        break;
      case FIELD:
        tint(o, theme::INK, shade::FIELD);
        border = edge_;
        break;
      case BLUE:
        tint(o, theme::ACCENT, LV_OPA_COVER);
        break;
      case GOOD:
        tint(o, theme::ACCENT, LV_OPA_COVER, Tone::GOOD);
        break;
      case TRAY:
        tint(o, theme::INK, shade::TRAY);
        break;
      case KEYCAP:
        tint(o, theme::INK, shade::KEY);
        border = std::max(edge_, tui::px(2));
        side = LV_BORDER_SIDE_BOTTOM;
        break;
      case FUNCTION:
        tint(o, theme::INK, shade::TRACK);
        border = std::max(edge_, tui::px(2));
        side = LV_BORDER_SIDE_BOTTOM;
        break;
      case SOFT:
        tint(o, theme::INK, shade::ROW);
        break;
      case OUTLINE:
        bare(o);
        border = std::max(edge_, tui::px(2));
        line = LV_OPA_COVER;
        line_role = theme::MUTED;
        break;
    }
    edge(o, border, line, side, line_role);
  }

  // A block changes its paint (a box ticked, a segment chosen): only when it differs.
  void repaint(lv_obj_t *o, Paint paint) {
    for (size_t i = 0; i < parts_.size(); i++) {
      Part &p = parts_.data()[i];
      if (p.obj == o && p.is_block) {
        if (p.paint != paint) {
          p.paint = paint;
          apply(p);
        }
        return;
      }
    }
  }

  void recolor(lv_obj_t *o, theme::Role role) {
    for (size_t i = 0; i < parts_.size(); i++) {
      Part &p = parts_.data()[i];
      if (p.obj == o && !p.is_block) {
        if (p.role != role) {
          p.role = role;
          tui::set_color(o, role);
        }
        return;
      }
    }
  }

  void paint_all() {
    for (size_t i = 0; i < parts_.size(); i++)
      apply(parts_.data()[i]);
  }

  void add_part(lv_obj_t *o, uint16_t views, theme::Role role, Paint paint, bool is_block) {
    parts_.push_back({o, views, role, paint, is_block});
    apply(parts_.data()[parts_.size() - 1]);
  }

  lv_obj_t *add_block(uint16_t views, int x, int y, int w, int h, Paint paint, bool key,
                      theme::Role role = theme::CARD) {
    lv_obj_t *o = tui::block(parent_, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, std::max(1, w), std::max(1, h));
    // The key lights under a finger, the card around it does not: on a core from plugin API 0.31.
    if (key && tessera::PLUGIN_API_MINOR >= 31)
      tui::takes_taps(o);
    add_part(o, views, role, paint, true);
    return o;
  }

  lv_obj_t *add_line(uint16_t views, Font font, theme::Role role, int x, int y, int w) {
    lv_obj_t *o = tui::label(parent_, font, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_width(o, std::max(1, w));
    add_part(o, views, role, ROLE, false);
    return o;
  }

  lv_obj_t *add_text(uint16_t views, theme::Role role, int x, int y, int w, int h, Font font = Font::BODY) {
    lv_obj_t *o = tui::text(parent_, font, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, std::max(1, w), std::max(1, h));
    add_part(o, views, role, ROLE, false);
    return o;
  }

  // A key: a block that lights under a finger, with its words (or an icon) in the middle.
  lv_obj_t *add_button(uint16_t views, uint8_t action, int index, int x, int y, int w, int h, const std::string &words,
                       Paint paint, theme::Role ink, Font font = Font::BODY_LARGE, bool pill = false,
                       lv_obj_t **label_out = nullptr) {
    lv_obj_t *block = add_block(views, x, y, w - gap_, h - gap_, paint, true);
    if (pill)
      round(block);
    lv_obj_t *label = add_line(views, font, ink, x, y + (h - gap_ - tui::line_height(font)) / 2, w - gap_);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(label, words);
    buttons_.push_back({x, y, w, h, views, action, index, block, label});
    if (label_out != nullptr)
      *label_out = label;
    return block;
  }

  void add_tap(uint16_t views, uint8_t action, int index, int x, int y, int w, int h, lv_obj_t *block) {
    buttons_.push_back({x, y, w, h, views, action, index, block, nullptr});
  }

  // A key and its words, shown or hidden together.
  void key_visible(lv_obj_t *block, bool on) {
    visible(block, on);
    for (size_t i = 0; i < buttons_.size(); i++) {
      const Button &b = buttons_.data()[i];
      if (b.block == block && b.label != nullptr)
        visible(b.label, on);
    }
  }

  const Button *hit(tessera::Point p, uint16_t view) const {
    for (size_t i = 0; i < buttons_.size(); i++) {
      const Button &b = buttons_.data()[i];
      if ((b.views & view) == 0 || (b.block != nullptr && lv_obj_has_flag(b.block, LV_OBJ_FLAG_HIDDEN)))
        continue;
      if (p.x >= b.x && p.x < b.x + b.w && p.y >= b.y && p.y < b.y + b.h)
        return &b;
    }
    return nullptr;
  }

  void show_views(uint16_t view) {
    for (size_t i = 0; i < parts_.size(); i++) {
      const Part &p = parts_.data()[i];
      visible(p.obj, (p.views & view) != 0);
    }
  }

  SpotifySearch *plugin_;
  lv_obj_t *parent_{nullptr};
  tessera::List<Part> parts_;
  tessera::List<Button> buttons_;
  int gap_{4}, pad_{6}, edge_{1}, body_h_{16}, title_h_{20}, key_line_{18}, icon_h_{20}, bar_h_{40};
  bool compact_{false};
};

// A pool of places for covers: a card has eight, and each view hands them to what it shows now.
class Covers {
 public:
  void make(lv_obj_t *parent, int count) {
    if (!tui::pictures())
      return;
    count_ = std::min(count, MAX);
    for (int i = 0; i < count_; i++) {
      places_[i] = tui::picture(parent);
      visible(places_[i], false);
    }
  }
  bool enabled() const { return count_ > 0; }
  void begin() { used_ = 0; }
  // A cover at this place; false when there is no place left (or no pictures on this board).
  bool put(int x, int y, int side, const std::string &url) {
    if (url.empty() || used_ >= count_)
      return false;
    lv_obj_t *p = places_[used_++];
    lv_obj_set_pos(p, x, y);
    lv_obj_set_size(p, side, side);
    lv_obj_set_style_radius(p, std::max(2, side / 10), 0);
    visible(p, true);
    tui::set_picture(p, url, tessera::Fit::COVER);
    return true;
  }
  void end() {
    for (int i = used_; i < count_; i++) {
      if (places_[i] != nullptr && !lv_obj_has_flag(places_[i], LV_OBJ_FLAG_HIDDEN)) {
        tui::set_picture(places_[i], "");
        visible(places_[i], false);
      }
    }
  }
  // Raise them over the blocks drawn under them (a row's block is made before; a picture made first lies under).
  void to_front() {
    for (int i = 0; i < count_; i++)
      lv_obj_move_foreground(places_[i]);
  }

 private:
  static constexpr int MAX = 8;
  lv_obj_t *places_[MAX]{};
  int count_{0};
  int used_{0};
};

// ---- The card ----------------------------------------------------------------------------------------------------
//
//   Home: the search field, the four pins (Edit to change them), recent searches, and what plays now;
//   Typing: the field with what you type, live results under it, the keyboard along the bottom;
//   Results: the kinds (All, Songs, Albums, Artists, Playlists) and the rows, page by page, More for the next ten;
//   An album, playlist or artist: its cover, Play, Shuffle and (an album) Queue, and its songs or albums;
//   A song tapped: Artist mix, Just this song, Add to queue; Go to album and Other speaker;
//   Speakers: Sonos speakers to tick (they play as one group), each with its volume, the volume of all, and the other
//     Spotify Connect speakers;
//   Pins: the four places, and your playlists, albums, artists and Liked songs to put in them.

enum View : uint16_t {
  HOME = 1,
  TYPING = 2,
  RESULTS = 4,
  DETAIL = 8,
  OPTIONS = 16,
  SPEAKERS_VIEW = 32,
  PINS_VIEW = 64,
};
static constexpr uint16_t LISTS = TYPING | RESULTS | DETAIL | PINS_VIEW;
static constexpr uint16_t PAGED = RESULTS | DETAIL | PINS_VIEW | SPEAKERS_VIEW;
static constexpr uint16_t ALL_VIEWS = HOME | LISTS | OPTIONS | SPEAKERS_VIEW;

enum Action : uint8_t {
  A_FIELD, A_SPEAKERS, A_EDIT_PINS, A_PIN, A_RECENT, A_PLAY_PAUSE, A_NEXT, A_PREVIOUS, A_ROW, A_FILTER, A_UP, A_DOWN,
  A_MORE, A_DONE, A_CLEAR, A_KEY, A_SPACE, A_BACKSPACE, A_MODE, A_SHIFT, A_HEAD_PLAY, A_HEAD_SHUFFLE, A_HEAD_QUEUE,
  A_MIX, A_JUST, A_QUEUE, A_ALBUM, A_OTHER_SPEAKER, A_SLOT, A_SLOT_CLEAR, A_TAB, A_ALL_DOWN, A_ALL_UP, A_SONOS,
  A_VOL_DOWN, A_VOL_UP, A_OTHER
};

constexpr int LIST_ROWS = 8;  // rows a list shows at most on one page
constexpr int CHIPS = 4;      // recent searches on Home

class MusicView : public Canvas {
  struct Row {
    lv_obj_t *block, *icon, *title, *sub, *right, *line;
    int button, y;
  };
  struct PinCell {
    lv_obj_t *block, *icon, *title, *sub;
    int x, y;
    bool two;
  };
  struct SpeakerRow {
    lv_obj_t *box, *tick, *name, *sub, *down, *down_label, *value, *up, *up_label, *line;
    int y, index;
  };

 public:
  explicit MusicView(SpotifySearch *plugin) : Canvas(plugin) {}

  void open(lv_obj_t *parent, int width, int height) {
    parent_ = parent;
    width_ = width;
    height_ = height;
    store_ = &plugin_->store();
    metrics();
    row_h_ = compact_ ? std::max(tui::mm(8), title_h_ + gap_ * 2) : std::max(tui::mm(9), title_h_ + body_h_ + gap_ * 3);
    covers_.make(parent_, 8);
    build_home();
    build_field();
    build_filters();
    build_rows();
    build_footer();
    build_keyboard();
    build_head();
    build_options();
    build_speakers();
    build_pins();
    covers_.to_front();
    const uint8_t first = store_->open_view;
    store_->open_view = 0;
    if (first == TYPING) {
      direct_ = true;
      go(TYPING);
    } else {
      go(HOME);
    }
    plugin_->ask_pins();
  }

  void on_state(JsonObjectConst data) {
    read_player(*store_, data);
    render();
  }
  void on_tick(uint32_t) { render(); }
  void on_theme() {
    paint_all();
    render();
  }

  // Letters, delete, the page keys and the volume keys may follow each other at once; anything else may not.
  bool tap_repeats() {
    const Button *b = hit(tessera::tap_point(), view_);
    if (b == nullptr)
      return false;
    switch (b->action) {
      case A_KEY:
      case A_SPACE:
      case A_BACKSPACE:
      case A_UP:
      case A_DOWN:
      case A_ALL_DOWN:
      case A_ALL_UP:
      case A_VOL_DOWN:
      case A_VOL_UP:
        return true;
      default:
        return false;
    }
  }

  void on_tap() {
    const Button *b = hit(tessera::tap_point(), view_);
    if (b == nullptr)
      return;
    act(b->action, b->index);
    render();
  }

  bool on_back() {
    if (direct_ && view_ == TYPING) {
      return false;  // it came straight from the tile's Search: Back closes it again
    }
    if (view_ == HOME)
      return false;
    back();
    return true;
  }

 private:
  // ---- Moving between views ----

  void go(uint16_t view) {
    if (view_ != 0 && view != view_ && depth_ < 6)
      stack_[depth_++] = view_;
    view_ = view;
    page_ = 0;
    if (view == TYPING) {
      shift_ = false;
      numbers_ = symbols_ = false;
    }
    show_views(view);
    layout();
    render();
  }

  void back() {
    uint16_t to = depth_ > 0 ? stack_[--depth_] : static_cast<uint16_t>(HOME);
    if (to == TYPING && view_ == RESULTS)
      to = depth_ > 0 ? stack_[--depth_] : static_cast<uint16_t>(HOME);
    view_ = to;
    page_ = 0;
    show_views(to);
    layout();
    render();
  }

  // In place of the view that shows (it is not gone back to).
  void replace(uint16_t view) {
    if (depth_ > 0 && stack_[depth_ - 1] == view)
      depth_--;
    view_ = view;
    page_ = 0;
    show_views(view);
    layout();
    render();
  }

  // ---- Making the parts (open only) ----

  void build_home() {
    const int key_w = std::max(tui::mm(10), bar_h_);
    // The search field (a tap opens the keyboard) and the speakers key.
    lv_obj_t *field = add_block(HOME, 0, 0, width_ - key_w - gap_, bar_h_ - gap_, FIELD, true);
    lv_obj_set_style_radius(field, gap_ * 3, 0);
    home_hint_ = add_line(HOME, Font::BODY_LARGE, theme::MUTED, pad_ * 2, (bar_h_ - gap_ - key_line_) / 2,
                          width_ - key_w - pad_ * 4);
    tui::set_text(home_hint_, plugin_->text("search_hint"));
    add_tap(HOME, A_FIELD, 0, 0, 0, width_ - key_w, bar_h_, field);
    add_button(HOME, A_SPEAKERS, 0, width_ - key_w, 0, key_w, bar_h_, tui::icon(ICON_SPEAKERS), TRACK, theme::INK,
               Font::ICON_SMALL, true);

    // Pinned, with Edit at the right.
    int y = bar_h_ + gap_;
    const int head_h = std::max(tui::mm(7), key_line_ + gap_ * 2);
    lv_obj_t *pinned = add_line(HOME, Font::BODY, theme::MUTED, pad_, y + (head_h - body_h_) / 2, width_ / 2);
    tui::set_text(pinned, plugin_->text("pinned"));
    const int edit_w = std::max(tui::mm(13), tui::text_width(plugin_->text("edit"), Font::BODY_LARGE) + pad_ * 3);
    add_button(HOME, A_EDIT_PINS, 0, width_ - edit_w, y, edit_w, head_h, plugin_->text("edit"), PLAIN, theme::ACCENT);
    y += head_h;

    // What plays now, along the bottom.
    now_h_ = compact_ ? std::max(tui::mm(10), title_h_ + gap_ * 2) : std::max(tui::mm(12), title_h_ + body_h_ + gap_ * 3);
    now_y_ = height_ - now_h_;
    lv_obj_t *now = add_block(HOME, 0, now_y_, width_, now_h_ - gap_, SOFT, false);
    lv_obj_set_style_radius(now, gap_ * 3, 0);
    now_side_ = now_h_ - gap_ * 3;
    now_icon_ = add_line(HOME, Font::ICON_SMALL, theme::MUTED, gap_ * 2, now_y_ + (now_h_ - gap_ - icon_h_) / 2, now_side_);
    lv_obj_set_style_text_align(now_icon_, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(now_icon_, tui::icon(ICON_MUSIC));
    const int keys_w = std::max(tui::mm(10), now_h_ - gap_ * 2);
    const int text_x = gap_ * 2 + now_side_ + pad_;
    const int text_w = width_ - text_x - keys_w * 2 - gap_;
    now_title_ = add_line(HOME, Font::TITLE, theme::INK, text_x, now_y_ + gap_ * 2, text_w);
    now_sub_ = add_line(HOME, Font::BODY, theme::MUTED, text_x, now_y_ + gap_ * 2 + title_h_, text_w);
    add_button(HOME, A_PLAY_PAUSE, 0, width_ - keys_w * 2, now_y_ + (now_h_ - keys_w) / 2, keys_w, keys_w, "", BLUE,
               theme::ON_ACCENT, Font::ICON_SMALL, true, &play_label_);
    add_button(HOME, A_NEXT, 0, width_ - keys_w, now_y_ + (now_h_ - keys_w) / 2, keys_w, keys_w, tui::icon(ICON_NEXT),
               PLAIN, theme::INK, Font::ICON_SMALL);
    add_tap(HOME, A_SPEAKERS, 0, 0, now_y_, width_ - keys_w * 2, now_h_, now);

    // Recent searches as chips, just above what plays.
    const int chip_h = std::max(tui::mm(8), key_line_ + gap_ * 2);
    chips_y_ = now_y_ - chip_h - gap_;
    recent_label_y_ = chips_y_ - body_h_ - gap_;
    recent_label_ = add_line(HOME, Font::BODY, theme::MUTED, pad_, recent_label_y_, width_);
    tui::set_text(recent_label_, plugin_->text("recent"));
    for (int i = 0; i < CHIPS; i++) {
      chips_[i] = add_button(HOME, A_RECENT, i, 0, chips_y_, 1, chip_h, "", TRACK, theme::INK, Font::BODY_LARGE, true,
                             &chip_labels_[i]);
      chip_button_[i] = static_cast<int>(buttons_.size()) - 1;
    }
    chip_h_ = chip_h;

    // The four pins, two by two, between Pinned and the recent searches (or what plays, without them).
    pins_y_ = y;
    int room = recent_label_y_ - gap_ - pins_y_;
    show_recent_ = room >= tui::mm(9) * 2 + gap_;
    if (!show_recent_)
      room = now_y_ - gap_ - pins_y_;
    pin_h_ = std::max(key_line_ + gap_ * 2, std::min(room / 2, std::max(tui::mm(11), title_h_ + body_h_ + gap_ * 3)));
    const int cell_w = width_ / 2;
    pin_side_ = pin_h_ - gap_ * 3;
    for (int i = 0; i < PINS; i++) {
      const int x = (i % 2) * cell_w;
      const int py = pins_y_ + (i / 2) * pin_h_;
      PinCell &p = pins_[i];
      p.x = x;
      p.y = py;
      p.block = add_block(HOME, x, py, cell_w - gap_, pin_h_ - gap_, SOFT, true);
      lv_obj_set_style_radius(p.block, gap_ * 2, 0);
      p.icon = add_line(HOME, Font::ICON_SMALL, theme::MUTED, x + gap_, py + (pin_h_ - gap_ - icon_h_) / 2, pin_side_);
      lv_obj_set_style_text_align(p.icon, LV_TEXT_ALIGN_CENTER, 0);
      const int tx = x + gap_ + pin_side_ + pad_;
      const int tw = cell_w - gap_ - (tx - x) - gap_;
      const bool two = pin_h_ >= title_h_ + body_h_ + gap_ * 2;
      p.title = add_line(HOME, Font::TITLE, theme::INK, tx, two ? py + (pin_h_ - gap_ - title_h_ - body_h_) / 2
                                                             : py + (pin_h_ - gap_ - title_h_) / 2, tw);
      p.sub = add_line(HOME, Font::BODY, theme::MUTED, tx, py + (pin_h_ - gap_ - title_h_ - body_h_) / 2 + title_h_, tw);
      if (!two)
        lv_obj_add_flag(p.sub, LV_OBJ_FLAG_HIDDEN);
      p.two = two;
      add_tap(HOME, A_PIN, i, x, py, cell_w, pin_h_, p.block);
    }
    pins_hint_ = add_text(HOME, theme::INK_SOFT, pad_, pins_y_ + pad_, width_ - pad_ * 2, pin_h_ * 2 - pad_ * 2);
    tui::set_text(pins_hint_, plugin_->text("pins_hint"));
  }

  // The search field of Typing and Results: what is typed, a key that clears it, and (typing) Done.
  void build_field() {
    const int done_w = std::max(tui::mm(16), tui::text_width(plugin_->text("done"), Font::TITLE) + pad_ * 4);
    field_w_ = width_ - done_w - gap_;
    field_block_ = add_block(TYPING | RESULTS, 0, 0, width_, bar_h_ - gap_, FIELD, true);
    lv_obj_set_style_radius(field_block_, gap_ * 3, 0);
    const int clear_w = std::max(tui::mm(8), bar_h_ - gap_);
    field_text_ = add_line(TYPING | RESULTS, Font::BODY_LARGE, theme::INK, pad_ * 2, (bar_h_ - gap_ - key_line_) / 2,
                           field_w_ - clear_w - pad_ * 3);
    clear_ = add_button(TYPING, A_CLEAR, 0, field_w_ - clear_w, 0, clear_w, bar_h_, tui::icon(ICON_CLOSE), PLAIN,
                        theme::MUTED, Font::ICON_SMALL);
    add_tap(RESULTS, A_FIELD, 0, 0, 0, width_, bar_h_, field_block_);
    done_ = add_button(TYPING, A_DONE, 0, width_ - done_w, 0, done_w, bar_h_, plugin_->text("done"), BLUE,
                       theme::ON_ACCENT, Font::TITLE, true);
  }

  // All, Songs, Albums, Artists, Playlists: chips under the field of Results; the tabs of Pins.
  void build_filters() {
    static const char *const WORDS[5] = {"kind_all", "kind_songs", "kind_albums", "kind_artists", "kind_playlists"};
    static const char *const TABS[4] = {"tab_playlists", "tab_albums", "tab_artists", "tab_liked"};
    filter_h_ = std::max(tui::mm(8), key_line_ + gap_ * 2);
    filter_y_ = bar_h_ + gap_;
    int widths[5];
    int total = 0;
    for (int i = 0; i < 5; i++) {
      widths[i] = tui::text_width(plugin_->text(WORDS[i]), Font::BODY_LARGE) + pad_ * 4;
      total += widths[i];
    }
    // Spread over the width when they fit, else as many equal parts.
    const bool fit = total <= width_;
    int x = 0;
    for (int i = 0; i < 5; i++) {
      const int w = fit ? widths[i] + (width_ - total) / 5 : width_ / 5;
      filters_[i] = add_button(RESULTS, A_FILTER, i, x, filter_y_, i == 4 ? width_ - x : w, filter_h_,
                               plugin_->text(WORDS[i]), TRACK, theme::INK, Font::BODY_LARGE, true, &filter_labels_[i]);
      x += w;
    }
    // Pins: the tabs of the library, under the places.
    for (int i = 0; i < 4; i++) {
      const int w = width_ / 4;
      tabs_[i] = add_button(PINS_VIEW, A_TAB, i, i * w, 0, i == 3 ? width_ - i * w : w, filter_h_,
                            plugin_->text(TABS[i]), TRACK, theme::INK, Font::BODY_LARGE, true, &tab_labels_[i]);
      tab_button_[i] = static_cast<int>(buttons_.size()) - 1;
    }
  }

  // One set of rows for every list: Typing's live results, Results, an album's songs, the library.
  void build_rows() {
    side_ = row_h_ - gap_ * 2;
    for (int i = 0; i < LIST_ROWS; i++) {
      Row &r = rows_[i];
      r.block = add_block(LISTS, 0, 0, width_, row_h_, PLAIN, true);
      lv_obj_set_style_radius(r.block, gap_ * 2, 0);
      r.icon = add_line(LISTS, Font::ICON_SMALL, theme::MUTED, 0, 0, side_);
      lv_obj_set_style_text_align(r.icon, LV_TEXT_ALIGN_CENTER, 0);
      r.title = add_line(LISTS, Font::TITLE, theme::INK, 0, 0, 1);
      r.sub = add_line(LISTS, Font::BODY, theme::MUTED, 0, 0, 1);
      r.right = add_line(LISTS, Font::BODY, theme::MUTED, 0, 0, 1);
      lv_obj_set_style_text_align(r.right, LV_TEXT_ALIGN_RIGHT, 0);
      r.line = add_block(LISTS, 0, 0, 1, edge_, LINE, false);
      lv_obj_set_style_radius(r.line, 0, 0);
      r.button = static_cast<int>(buttons_.size());
      add_tap(LISTS, A_ROW, i, 0, 0, width_, row_h_, r.block);
    }
    list_note_ = add_text(LISTS | SPEAKERS_VIEW, theme::INK_SOFT, pad_, 0, width_ - pad_ * 2, body_h_ * 3);
  }

  // At the bottom of a list: Up and Down, and between them More (a search's next ten), Done, or a word.
  void build_footer() {
    footer_y_ = height_ - bar_h_;
    const int w = std::max(tui::mm(12), bar_h_);
    up_ = add_button(PAGED, A_UP, 0, 0, footer_y_, w, bar_h_, tui::icon(ICON_UP), TRACK, theme::INK, Font::ICON_SMALL,
                     true);
    down_ = add_button(PAGED, A_DOWN, 0, width_ - w, footer_y_, w, bar_h_, tui::icon(ICON_DOWN), TRACK, theme::INK,
                       Font::ICON_SMALL, true);
    const int mid_w = std::min(width_ - w * 2 - gap_ * 2, std::max(tui::mm(24), width_ / 3));
    const int mid_x = (width_ - mid_w) / 2;
    more_ = add_button(RESULTS | DETAIL | PINS_VIEW, A_MORE, 0, mid_x, footer_y_, mid_w, bar_h_, plugin_->text("more"),
                       TRACK, theme::INK, Font::BODY_LARGE, true);
    finish_ = add_button(PINS_VIEW | SPEAKERS_VIEW, A_DONE, 0, mid_x, footer_y_, mid_w, bar_h_, plugin_->text("done"),
                         BLUE, theme::ON_ACCENT, Font::TITLE, true);
    footer_note_ = add_line(PAGED, Font::BODY, theme::MUTED, w, footer_y_ + (bar_h_ - gap_ - body_h_) / 2, width_ - w * 2);
    lv_obj_set_style_text_align(footer_note_, LV_TEXT_ALIGN_CENTER, 0);
  }

  // A phone's keyboard along the bottom of the glass.
  void build_keyboard() {
    static constexpr const char *LETTERS = "qwertyuiopasdfghjklzxcvbnm";
    const int lens[] = {10, 9, 7};
    const int total = 4;
    const int room = height_ - bar_h_;
    const int most = std::max(total * key_line_, room * 55 / 100);
    const int kb_h = std::min(total * tui::mm(9), most);
    const int key_h = kb_h / total;
    kb_y_ = height_ - key_h * total;
    lv_obj_t *tray = add_block(TYPING, 0, kb_y_ - gap_, width_, height_ - kb_y_ + gap_, TRAY, false);
    lv_obj_set_style_radius(tray, 0, 0);
    const int w = width_ / 10;
    int key = 0;
    for (int r = 0; r < 3; r++) {
      const int x0 = (width_ - lens[r] * w) / 2;
      for (int i = 0; i < lens[r]; i++, key++) {
        add_button(TYPING, A_KEY, key, x0 + i * w, kb_y_ + r * key_h, w, key_h, std::string(1, LETTERS[key]), KEYCAP,
                   theme::INK, Font::BODY_LARGE, false, &key_labels_[key]);
      }
    }
    const int last = kb_y_ + 3 * key_h;
    const int u = width_ / 10;
    add_button(TYPING, A_MODE, 0, 0, last, u * 2, key_h, plugin_->text("numbers"), FUNCTION, theme::INK,
               Font::BODY_LARGE, false, &mode_label_);
    add_button(TYPING, A_SHIFT, 0, u * 2, last, u * 2, key_h, "", FUNCTION, theme::INK, Font::BODY_LARGE, false,
               &shift_label_);
    shift_block_ = parts_.data()[parts_.size() - 2].obj;
    copy(shift_glyph_, std::string(tui::covers("⇧", Font::BODY_LARGE) ? "⇧" : plugin_->text("shift")));
    add_button(TYPING, A_SPACE, 0, u * 4, last, u * 4, key_h, plugin_->text("space"), KEYCAP, theme::INK);
    const std::string del = tui::covers("⌫", Font::BODY_LARGE) ? "⌫" : plugin_->text("del");
    add_button(TYPING, A_BACKSPACE, 0, u * 8, last, width_ - u * 8, key_h, del, FUNCTION, theme::INK);
  }

  // The top of an album, playlist or artist (and of a song tapped): its cover, name, second line, and its keys.
  void build_head() {
    head_side_ = std::max(row_h_, std::min(tui::mm(22), height_ / 4));
    head_icon_ = add_line(DETAIL | OPTIONS, Font::ICON, theme::MUTED, 0,
                          (head_side_ - tui::line_height(Font::ICON)) / 2, head_side_);
    lv_obj_set_style_text_align(head_icon_, LV_TEXT_ALIGN_CENTER, 0);
    head_frame_ = add_block(DETAIL | OPTIONS, 0, 0, head_side_, head_side_, TRACK, false);
    lv_obj_move_background(head_frame_);
    const int tx = head_side_ + pad_ * 2;
    const int tw = width_ - tx;
    head_kind_ = add_line(DETAIL | OPTIONS, Font::BODY, theme::MUTED, tx, gap_, tw);
    head_title_ = add_text(DETAIL | OPTIONS, theme::INK, tx, gap_ + body_h_, tw, title_h_ * 2, Font::TITLE);
    head_sub_ = add_line(DETAIL | OPTIONS, Font::BODY, theme::INK_SOFT, tx, gap_ + body_h_ + title_h_ * 2, tw);
    // Play, Shuffle and Queue (an album).
    head_keys_y_ = head_side_ + gap_ * 2;
    const int kw = width_ / 3;
    head_play_ = add_button(DETAIL, A_HEAD_PLAY, 0, 0, head_keys_y_, kw, bar_h_, plugin_->text("play"), BLUE,
                            theme::ON_ACCENT, Font::TITLE, true, &head_play_label_);
    head_play_button_ = static_cast<int>(buttons_.size()) - 1;
    head_shuffle_ = add_button(DETAIL, A_HEAD_SHUFFLE, 0, kw, head_keys_y_, kw, bar_h_, plugin_->text("shuffle"), TRACK,
                               theme::INK, Font::BODY_LARGE, true, &head_shuffle_label_);
    head_shuffle_button_ = static_cast<int>(buttons_.size()) - 1;
    head_queue_ = add_button(DETAIL, A_HEAD_QUEUE, 0, kw * 2, head_keys_y_, width_ - kw * 2, bar_h_,
                             plugin_->text("queue_album"), TRACK, theme::INK, Font::BODY_LARGE, true, &head_queue_label_);
  }

  // A song tapped: three ways to play it, large, and two smaller keys under them.
  void build_options() {
    int y = head_side_ + gap_ * 3;
    const int small_h = bar_h_;
    const int room = height_ - y - small_h - gap_;
    const int key_h = std::max(bar_h_, std::min(room / 3, std::max(tui::mm(12), key_line_ + body_h_ + gap_ * 3)));
    static const uint8_t ACTIONS[3] = {A_MIX, A_JUST, A_QUEUE};
    static const char *const WORDS[3] = {"artist_mix", "just_this", "add_queue"};
    static const char *const SUBS[3] = {"artist_mix_sub", "just_this_sub", "add_queue_sub"};
    static const uint32_t ICONS[3] = {ICON_RADIO, ICON_PLAY, ICON_QUEUE};
    for (int i = 0; i < 3; i++) {
      lv_obj_t *b = add_block(OPTIONS, 0, y, width_, key_h - gap_, i == 0 ? BLUE : TRACK, true);
      lv_obj_set_style_radius(b, gap_ * 3, 0);
      const theme::Role ink = i == 0 ? theme::ON_ACCENT : theme::INK;
      lv_obj_t *icon = add_line(OPTIONS, Font::ICON_SMALL, ink, pad_ * 2, y + (key_h - gap_ - icon_h_) / 2, icon_h_ * 2);
      tui::set_text(icon, tui::icon(ICONS[i]));
      const int tx = pad_ * 3 + icon_h_ * 2;
      const bool two = key_h - gap_ >= key_line_ + body_h_ + gap_;
      lv_obj_t *t = add_line(OPTIONS, Font::BODY_LARGE, ink, tx, two ? y + (key_h - gap_ - key_line_ - body_h_) / 2
                                                                       : y + (key_h - gap_ - key_line_) / 2, width_ - tx - pad_);
      tui::set_text(t, plugin_->text(WORDS[i]));
      if (two) {
        lv_obj_t *s = add_line(OPTIONS, Font::BODY, i == 0 ? theme::ON_ACCENT : theme::MUTED, tx,
                               y + (key_h - gap_ - key_line_ - body_h_) / 2 + key_line_, width_ - tx - pad_);
        option_subs_[i] = s;
        tui::set_text(s, plugin_->text(SUBS[i]));
      }
      add_tap(OPTIONS, ACTIONS[i], 0, 0, y, width_, key_h, b);
      y += key_h;
    }
    const int half = width_ / 2;
    go_album_ = add_button(OPTIONS, A_ALBUM, 0, 0, y + gap_, half, small_h, plugin_->text("go_album"), PLAIN,
                           theme::ACCENT);
    add_button(OPTIONS, A_OTHER_SPEAKER, 0, half, y + gap_, width_ - half, small_h, plugin_->text("other_speaker"), PLAIN,
               theme::ACCENT);
  }

  // Speakers: All with its volume at the top, then a row per speaker.
  void build_speakers() {
    const int key_w = std::max(tui::mm(10), bar_h_);
    const int all_h = bar_h_;
    lv_obj_t *all = add_line(SPEAKERS_VIEW, Font::TITLE, theme::INK, pad_, (all_h - title_h_) / 2,
                             width_ - key_w * 3 - pad_);
    tui::set_text(all, plugin_->text("all_speakers"));
    add_button(SPEAKERS_VIEW, A_ALL_DOWN, 0, width_ - key_w * 3, 0, key_w, all_h, tui::icon(ICON_MINUS), TRACK,
               theme::INK, Font::ICON_SMALL, true);
    all_value_ = add_line(SPEAKERS_VIEW, Font::TITLE, theme::INK, width_ - key_w * 2, (all_h - title_h_) / 2, key_w);
    lv_obj_set_style_text_align(all_value_, LV_TEXT_ALIGN_CENTER, 0);
    add_button(SPEAKERS_VIEW, A_ALL_UP, 0, width_ - key_w, 0, key_w, all_h, tui::icon(ICON_PLUS), TRACK, theme::INK,
               Font::ICON_SMALL, true);
    speakers_top_ = all_h + gap_;
    const int room = footer_y_ - gap_ - speakers_top_;
    speaker_h_ = std::max(bar_h_, std::min(row_h_, room / 3));
    speaker_rows_ = std::max(1, std::min(LIST_ROWS, room / speaker_h_));
    const int box = std::min(speaker_h_ - gap_ * 3, tui::mm(7));
    for (int i = 0; i < speaker_rows_; i++) {
      SpeakerRow &r = speaker_rows_of_[i];
      const int y = speakers_top_ + i * speaker_h_;
      r.y = y;
      r.box = add_block(SPEAKERS_VIEW, pad_, y + (speaker_h_ - box) / 2, box, box, OUTLINE, false);
      lv_obj_set_style_radius(r.box, std::max(2, box / 4), 0);
      r.tick = add_line(SPEAKERS_VIEW, Font::ICON_SMALL, theme::ON_ACCENT, pad_, y + (speaker_h_ - icon_h_) / 2, box);
      lv_obj_set_style_text_align(r.tick, LV_TEXT_ALIGN_CENTER, 0);
      tui::set_text(r.tick, tui::icon(ICON_CHECK));
      const int tx = pad_ * 3 + box;
      const int tw = width_ - tx - key_w * 3;
      r.name = add_line(SPEAKERS_VIEW, Font::TITLE, theme::INK, tx, y + (speaker_h_ - title_h_ - body_h_) / 2, tw);
      r.sub = add_line(SPEAKERS_VIEW, Font::BODY, theme::MUTED, tx, y + (speaker_h_ - title_h_ - body_h_) / 2 + title_h_,
                       tw);
      r.down = add_button(SPEAKERS_VIEW, A_VOL_DOWN, i, width_ - key_w * 3, y + (speaker_h_ - key_w) / 2, key_w, key_w,
                          tui::icon(ICON_MINUS), TRACK, theme::INK, Font::ICON_SMALL, true, &r.down_label);
      r.value = add_line(SPEAKERS_VIEW, Font::BODY_LARGE, theme::INK, width_ - key_w * 2,
                         y + (speaker_h_ - key_line_) / 2, key_w);
      lv_obj_set_style_text_align(r.value, LV_TEXT_ALIGN_CENTER, 0);
      r.up = add_button(SPEAKERS_VIEW, A_VOL_UP, i, width_ - key_w, y + (speaker_h_ - key_w) / 2, key_w, key_w,
                        tui::icon(ICON_PLUS), TRACK, theme::INK, Font::ICON_SMALL, true, &r.up_label);
      r.line = add_block(SPEAKERS_VIEW, tx, y + speaker_h_ - edge_, width_ - tx, edge_, LINE, false);
      lv_obj_set_style_radius(r.line, 0, 0);
      add_tap(SPEAKERS_VIEW, A_SONOS, i, 0, y, width_ - key_w * 3, speaker_h_, r.name);
    }
  }

  // Pins: the four places at the top (the one chosen marked), Clear, and the tabs under them.
  void build_pins() {
    const int clear_w = std::max(tui::mm(10), bar_h_);
    const int w = (width_ - clear_w) / 4;
    for (int i = 0; i < PINS; i++) {
      slots_[i] = add_button(PINS_VIEW, A_SLOT, i, i * w, 0, w, bar_h_, "", TRACK, theme::INK, Font::BODY, true,
                             &slot_labels_[i]);
    }
    add_button(PINS_VIEW, A_SLOT_CLEAR, 0, width_ - clear_w, 0, clear_w, bar_h_, tui::icon(ICON_CLOSE), PLAIN,
               theme::MUTED, Font::ICON_SMALL);
    // The tabs, under the places.
    for (int i = 0; i < 4; i++) {
      Button &b = buttons_.data()[tab_button_[i]];
      const int y = bar_h_ + gap_;
      b.y = y;
      lv_obj_set_y(tabs_[i], y);
      lv_obj_set_y(tab_labels_[i], y + (filter_h_ - gap_ - key_line_) / 2);
    }
  }

  // ---- Where the parts of each view go ----

  void layout() {
    covers_.begin();
    if (view_ & LISTS) {
      int top = 0, bottom = footer_y_;
      if (view_ == TYPING) {
        top = bar_h_ + gap_;
        bottom = kb_y_ - gap_ * 2;
      } else if (view_ == RESULTS) {
        top = filter_y_ + filter_h_ + gap_;
      } else if (view_ == DETAIL) {
        top = head_keys_y_ + bar_h_ + gap_;
      } else if (view_ == PINS_VIEW) {
        top = bar_h_ + gap_ + filter_h_ + gap_;
      }
      list_top_ = top;
      const int room = bottom - top;
      list_rows_ = std::max(0, std::min(LIST_ROWS, room / row_h_));
      for (int i = 0; i < LIST_ROWS; i++) {
        Row &r = rows_[i];
        const int y = top + i * row_h_;
        r.y = y;
        lv_obj_set_pos(r.block, 0, y);
        lv_obj_set_pos(r.icon, gap_, y + (row_h_ - icon_h_) / 2);
        const int tx = gap_ + side_ + pad_;
        const int right_w = tui::text_width("00:00", Font::BODY) + pad_;
        const bool two = !compact_;
        lv_obj_set_pos(r.title, tx, two ? y + (row_h_ - title_h_ - body_h_) / 2 : y + (row_h_ - title_h_) / 2);
        lv_obj_set_width(r.title, width_ - tx - right_w - pad_);
        lv_obj_set_pos(r.sub, tx, y + (row_h_ - title_h_ - body_h_) / 2 + title_h_);
        lv_obj_set_width(r.sub, width_ - tx - right_w - pad_);
        lv_obj_set_pos(r.right, width_ - right_w - pad_, y + (row_h_ - body_h_) / 2);
        lv_obj_set_width(r.right, right_w);
        lv_obj_set_pos(r.line, tx, y + row_h_ - edge_);
        lv_obj_set_width(r.line, width_ - tx);
        Button &b = buttons_.data()[r.button];
        b.y = y;
        b.h = row_h_;
        if (i >= list_rows_)
          hide_row(r);
      }
      lv_obj_set_y(list_note_, top + pad_);
    } else {
      lv_obj_set_y(list_note_, speakers_top_ + pad_);
    }
    if (view_ == RESULTS) {
      lv_obj_set_y(field_block_, 0);
    }
  }

  static void hide_row(Row &r) {
    visible(r.block, false);
    visible(r.icon, false);
    visible(r.title, false);
    visible(r.sub, false);
    visible(r.right, false);
    visible(r.line, false);
  }

  // ---- What each view shows now ----

  // The rows of the list in view: what it shows, skipping explicit songs when they are not wanted.
  int listed(const Item **out, int most) {
    const Item *from = nullptr;
    int count = 0;
    switch (view_) {
      case TYPING:
      case RESULTS:
        from = store_->rows;
        count = store_->row_count;
        break;
      case DETAIL:
        from = store_->detail;
        count = store_->detail_count;
        break;
      case PINS_VIEW:
        if (store_->library_kind == 3) {
          memset(&liked_, 0, sizeof liked_);
          liked_.k = 'l';
          copy(liked_.id, std::string("liked"));
          copy(liked_.title, std::string(plugin_->text("liked_songs")));
          copy(liked_.sub, std::string(plugin_->text("liked_sub")));
          out[0] = &liked_;
          return 1;
        }
        from = store_->library;
        count = store_->library_count;
        break;
      default:
        return 0;
    }
    const bool explicit_ok = plugin_->show_explicit();
    int n = 0;
    for (int i = 0; i < count && n < most; i++) {
      if (!explicit_ok && from[i].explicit_)
        continue;
      out[n++] = &from[i];
    }
    return n;
  }

  std::string kind_word(char k) const {
    switch (k) {
      case 'a':
        return plugin_->text("an_album");
      case 'r':
        return plugin_->text("an_artist");
      case 'p':
        return plugin_->text("a_playlist");
      case 'l':
        return plugin_->text("liked_songs");
      default:
        return plugin_->text("a_song");
    }
  }

  void render() {
    if (store_ == nullptr)
      return;
    covers_.begin();
    switch (view_) {
      case HOME:
        render_home();
        break;
      case TYPING:
      case RESULTS:
      case DETAIL:
      case PINS_VIEW:
        render_list();
        break;
      case OPTIONS:
        render_head(chosen_);
        break;
      case SPEAKERS_VIEW:
        render_speakers();
        break;
      default:
        break;
    }
    covers_.end();
  }

  void render_home() {
    Store &s = *store_;
    // The pins.
    for (int i = 0; i < PINS; i++) {
      PinCell &p = pins_[i];
      const Item &it = s.pins[i];
      const bool used = it.id[0] != 0;
      visible(p.block, s.pins_known);
      visible(p.title, s.pins_known);
      visible(p.sub, s.pins_known && p.two);
      tui::set_text(p.title, used ? std::string(it.title) : tessera::format(plugin_->text("empty_place"), i + 1));
      recolor(p.title, used ? theme::INK : theme::MUTED);
      tui::set_text(p.sub, used ? (it.sub[0] ? std::string(it.sub) : kind_word(it.k)) : std::string());
      const bool pic = used && s.pins_known &&
                       covers_.put(p.x + gap_, p.y + (pin_h_ - gap_ - pin_side_) / 2, pin_side_, cover_url(it));
      visible(p.icon, s.pins_known && !pic);
      tui::set_text(p.icon, tui::icon(used ? icon_of(it.k) : ICON_PLUS));
    }
    visible(pins_hint_, !s.pins_known);
    tui::set_text(pins_hint_, plugin_->text("pins_loading"));
    // The recent searches, as many as fit on one line.
    int x = 0, shown = 0;
    for (int i = 0; i < CHIPS; i++) {
      const bool has = show_recent_ && s.recent[i][0];
      int w = has ? tui::text_width(s.recent[i], Font::BODY_LARGE) + pad_ * 4 : 0;
      w = std::min(w, width_);
      const bool fits = has && x + w <= width_;
      visible(chips_[i], fits);
      visible(chip_labels_[i], fits);
      if (fits) {
        lv_obj_set_pos(chips_[i], x, chips_y_);
        lv_obj_set_width(chips_[i], w - gap_);
        lv_obj_set_pos(chip_labels_[i], x, chips_y_ + (chip_h_ - gap_ - key_line_) / 2);
        lv_obj_set_width(chip_labels_[i], w - gap_);
        tui::set_text(chip_labels_[i], s.recent[i]);
        Button &b = buttons_.data()[chip_button_[i]];
        b.x = x;
        b.w = w;
        x += w;
        shown++;
      }
    }
    visible(recent_label_, shown > 0);
    // What plays.
    std::string title = s.title, sub = s.artist;
    if (is_off(s) || !title[0]) {
      title = plugin_->text(s.have_player ? "nothing_playing" : "choose_player");
      sub = s.have_player ? plugin_->text("tap_play") : std::string();
    }
    if (s.source[0] && !is_off(s))
      sub = sub.empty() ? std::string(s.source) : sub + sep() + s.source;
    if (s.note[0] && esphome::millis() < s.note_until)
      sub = s.note;
    tui::set_text(now_title_, title);
    tui::set_text(now_sub_, sub);
    tui::set_text(play_label_, tui::icon(is_playing(s) ? ICON_PAUSE : ICON_PLAY));
    const bool pic = s.player[0] && !is_off(s) && s.title[0] &&
                     covers_.put(gap_ * 2, now_y_ + (now_h_ - gap_ - now_side_) / 2, now_side_,
                                 std::string("cover:") + s.player);
    visible(now_icon_, !pic);
  }

  void render_head(const Item &it) {
    tui::set_text(head_kind_, kind_word(it.k));
    tui::set_text(head_title_, it.title);
    tui::set_text(head_sub_, it.sub);
    const bool pic = covers_.put(0, 0, head_side_, cover_url(it));
    visible(head_icon_, !pic);
    tui::set_text(head_icon_, tui::icon(icon_of(it.k)));
    if (view_ == OPTIONS) {
      key_visible(go_album_, it.album[0] != 0);
      const std::string mix = tessera::fill(plugin_->text("artist_mix_sub"), "artist",
                                            trimmed(std::string(it.sub).substr(0, std::string(it.sub).find(',')).c_str()));
      if (option_subs_[0] != nullptr)
        tui::set_text(option_subs_[0], mix);
    }
  }

  void render_list() {
    Store &s = *store_;
    // The field.
    if (view_ == TYPING || view_ == RESULTS) {
      std::string text = s.draft;
      const bool empty = text.empty();
      if (view_ == TYPING)
        text += "|";
      tui::set_text(field_text_, empty && view_ == RESULTS ? plugin_->text("search_hint") : text);
      recolor(field_text_, empty && view_ == RESULTS ? theme::MUTED : theme::INK);
      lv_obj_set_width(field_block_, view_ == TYPING ? field_w_ - gap_ : width_ - gap_);
      key_visible(clear_, view_ == TYPING && !empty);
    }
    if (view_ == TYPING)
      render_keys();
    if (view_ == RESULTS) {
      for (int i = 0; i < 5; i++)
        repaint(filters_[i], s.kind == i ? SEGMENT : TRACK);
    }
    if (view_ == DETAIL) {
      render_head(s.head);
      const bool album = s.head.k == 'a';
      visible(head_queue_, album);
      visible(head_queue_label_, album);
      // Play and Shuffle share the row with Queue (an album), or take it alone.
      const int kw = album ? width_ / 3 : width_ / 2;
      Button &play = buttons_.data()[head_play_button_];
      Button &shuffle = buttons_.data()[head_shuffle_button_];
      play.x = 0;
      play.w = kw;
      shuffle.x = kw;
      shuffle.w = kw;
      lv_obj_set_x(head_play_, 0);
      lv_obj_set_width(head_play_, kw - gap_);
      lv_obj_set_x(head_play_label_, 0);
      lv_obj_set_width(head_play_label_, kw - gap_);
      lv_obj_set_x(head_shuffle_, kw);
      lv_obj_set_width(head_shuffle_, kw - gap_);
      lv_obj_set_x(head_shuffle_label_, kw);
      lv_obj_set_width(head_shuffle_label_, kw - gap_);
    }
    if (view_ == PINS_VIEW) {
      for (int i = 0; i < PINS; i++) {
        const Item &it = s.pins[i];
        tui::set_text(slot_labels_[i], it.id[0] ? std::string(it.title)
                                                : tessera::format(plugin_->text("place_n"), i + 1));
        repaint(slots_[i], i == slot_ ? SEGMENT : TRACK);
      }
      for (int i = 0; i < 4; i++)
        repaint(tabs_[i], s.library_kind == i ? SEGMENT : TRACK);
    }

    // The rows.
    const Item *items[MAX_ROWS];
    const int n = listed(items, MAX_ROWS);
    const int per = std::max(1, list_rows_);
    const int pages = std::max(1, (n + per - 1) / per);
    if (page_ >= pages)
      page_ = pages - 1;
    if (view_ == TYPING)
      page_ = 0;
    const int first = page_ * per;
    shown_count_ = 0;
    for (int i = 0; i < LIST_ROWS; i++) {
      Row &r = rows_[i];
      const int at = first + i;
      if (i >= list_rows_ || at >= n) {
        hide_row(r);
        shown_[i] = nullptr;
        continue;
      }
      const Item &it = *items[at];
      shown_[i] = &it;
      shown_count_++;
      visible(r.block, true);
      visible(r.title, true);
      visible(r.sub, !compact_);
      visible(r.right, true);
      visible(r.line, i + 1 < list_rows_ && at + 1 < n);
      tui::set_text(r.title, it.title);
      std::string sub = it.sub;
      if (view_ != DETAIL || store_->head.k != 'a') {
        const std::string kind = kind_word(it.k);
        sub = sub.empty() ? kind : (it.k == 't' ? sub : kind + sep() + sub);
      }
      if (it.explicit_)
        sub = std::string(plugin_->text("explicit")) + sep() + sub;
      tui::set_text(r.sub, sub);
      std::string right = it.k == 't' ? duration(it.seconds) : std::string();
      if (view_ == PINS_VIEW) {
        int pinned_at = -1;
        for (int k = 0; k < PINS; k++) {
          if (s.pins[k].id[0] && strcmp(s.pins[k].id, it.id) == 0)
            pinned_at = k;
        }
        right = pinned_at >= 0 ? tessera::format(plugin_->text("place_n"), pinned_at + 1) : std::string();
      }
      tui::set_text(r.right, right);
      const bool pic = covers_.put(gap_, r.y + gap_, side_, cover_url(it));
      visible(r.icon, !pic);
      tui::set_text(r.icon, tui::icon(icon_of(it.k)));
    }

    // A word where there are no rows: searching, nothing found, type something.
    std::string note;
    Ask ask = IDLE;
    if (view_ == TYPING || view_ == RESULTS) {
      ask = s.search;
      if (trimmed(s.draft).size() < 2)
        note = plugin_->text("type_two");
      else if (n == 0 && ask == ASKING)
        note = plugin_->text("searching");
      else if (n == 0 && ask == FAILED)
        note = plugin_->text("search_failed");
      else if (n == 0 && ask == DONE)
        note = plugin_->text("nothing_found");
    } else if (view_ == DETAIL) {
      ask = s.opening;
      if (n == 0 && ask == ASKING)
        note = plugin_->text("loading");
      else if (n == 0 && s.detail_hidden && s.head.k == 'p')
        note = plugin_->text("playlist_hidden");
      else if (n == 0 && (ask == FAILED || ask == DONE))
        note = plugin_->text("nothing_here");
    } else if (view_ == PINS_VIEW && s.library_kind != 3) {
      ask = s.library_ask;
      if (n == 0 && ask == ASKING)
        note = plugin_->text("loading");
      else if (n == 0)
        note = plugin_->text("library_empty");
    }
    tui::set_text(list_note_, note);
    visible(list_note_, !note.empty() && (view_ & LISTS));

    // The footer.
    if (view_ != TYPING) {
      key_visible(up_, page_ > 0);
      key_visible(down_, page_ + 1 < pages);
      const bool can_more = page_ + 1 >= pages && n > 0 &&
                            ((view_ == RESULTS && s.more && s.shown_kind != 0) || (view_ == DETAIL && s.detail_more) ||
                             (view_ == PINS_VIEW && s.library_more && s.library_kind != 3));
      key_visible(more_, can_more && view_ != PINS_VIEW);
      key_visible(finish_, view_ == PINS_VIEW);
      std::string word;
      if (s.note[0] && esphome::millis() < s.note_until)
        word = s.note;
      else if (view_ == RESULTS && n > 0 && s.shown_kind == 0 && !can_more)
        word = plugin_->text("pick_kind");
      else if (pages > 1 && !can_more)
        word = tessera::fill(tessera::fill(plugin_->text("page_of"), "page", std::to_string(page_ + 1)).c_str(),
                             "pages", std::to_string(pages));
      if (view_ == PINS_VIEW && s.library_more && page_ + 1 >= pages)
        word.clear();
      tui::set_text(footer_note_, word);
      visible(footer_note_, !word.empty() && !can_more && view_ != PINS_VIEW);
      if (view_ == PINS_VIEW && s.library_more && page_ + 1 >= pages && n > 0) {
        // The library has more: Down asks for it.
        key_visible(down_, true);
      }
    }
  }

  void render_keys() {
    static constexpr const char *LETTERS = "qwertyuiopasdfghjklzxcvbnm";
    static constexpr const char *NUMBERS = "1234567890-/:;()&@\".,?!'+=";
    static constexpr const char *SYMBOLS = "[]{}#%^*+=_\\|~<>$&@:;.,?!'";
    const char *keys = numbers_ ? (symbols_ ? SYMBOLS : NUMBERS) : LETTERS;
    for (int i = 0; i < 26; i++) {
      char c = keys[i];
      if (!numbers_ && shift_)
        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
      tui::set_text(key_labels_[i], std::string(1, c));
    }
    tui::set_text(mode_label_, plugin_->text(numbers_ ? "letters" : "numbers"));
    tui::set_text(shift_label_, numbers_ ? plugin_->text(symbols_ ? "numbers" : "symbols") : std::string(shift_glyph_));
    repaint(shift_block_, (!numbers_ && shift_) ? SEGMENT : FUNCTION);
  }

  void render_speakers() {
    Store &s = *store_;
    // Volume of all: the group's average, or the player's.
    int sum = 0, count = 0;
    for (int i = 0; i < s.sonos_count; i++) {
      if (s.sonos[i].grouped) {
        sum += s.sonos[i].volume;
        count++;
      }
    }
    const int all = count > 0 ? (sum + count / 2) / count : s.player_volume;
    tui::set_text(all_value_, all >= 0 ? std::to_string(all) : std::string("-"));
    const int total = s.sonos_count + s.other_count;
    const int per = std::max(1, speaker_rows_);
    const int pages = std::max(1, (total + per - 1) / per);
    if (page_ >= pages)
      page_ = pages - 1;
    for (int i = 0; i < speaker_rows_; i++) {
      SpeakerRow &r = speaker_rows_of_[i];
      const int at = page_ * per + i;
      const bool on = at < total;
      const bool sonos = at < s.sonos_count;
      visible(r.box, on);
      visible(r.name, on);
      visible(r.sub, on);
      visible(r.line, on && i + 1 < speaker_rows_ && at + 1 < total);
      visible(r.down, on && sonos);
      visible(r.down_label, on && sonos);
      visible(r.up, on && sonos);
      visible(r.up_label, on && sonos);
      visible(r.value, on && sonos);
      r.index = at;
      if (!on) {
        visible(r.tick, false);
        continue;
      }
      if (sonos) {
        const Sonos &sp = s.sonos[at];
        tui::set_text(r.name, sp.name);
        tui::set_text(r.sub, plugin_->text(sp.grouped ? "sonos_playing" : "sonos"));
        recolor(r.sub, sp.grouped ? theme::INK_SOFT : theme::MUTED);
        tui::set_text(r.value, std::to_string(sp.volume));
        repaint(r.box, sp.chosen ? GOOD : OUTLINE);
        lv_obj_set_style_radius(r.box, std::max<int>(2, static_cast<int>(lv_obj_get_width(r.box)) / 4), 0);
        visible(r.tick, sp.chosen);
      } else {
        const Other &o = s.others[at - s.sonos_count];
        tui::set_text(r.name, o.name);
        tui::set_text(r.sub, plugin_->text(o.active ? "other_playing" : "other"));
        recolor(r.sub, o.active ? theme::INK_SOFT : theme::MUTED);
        repaint(r.box, o.active ? GOOD : OUTLINE);
        round(r.box);
        visible(r.tick, o.active);
      }
    }
    std::string note;
    if (total == 0)
      note = plugin_->text(s.speakers == ASKING ? "loading" : s.speakers == FAILED ? "speakers_failed" : "no_speakers");
    tui::set_text(list_note_, note);
    visible(list_note_, !note.empty());
    key_visible(up_, page_ > 0);
    key_visible(down_, page_ + 1 < pages);
    key_visible(more_, false);
    visible(footer_note_, false);
    key_visible(finish_, true);
  }

  // ---- What a tap does ----

  void act(uint8_t action, int index) {
    Store &s = *store_;
    switch (action) {
      case A_FIELD:
        go(TYPING);
        return;
      case A_SPEAKERS:
        for (int i = 0; i < s.sonos_count; i++)
          s.sonos[i].chosen = s.sonos[i].grouped;
        plugin_->ask_speakers();
        go(SPEAKERS_VIEW);
        return;
      case A_EDIT_PINS:
        slot_ = 0;
        for (int i = 0; i < PINS; i++) {
          if (!s.pins[i].id[0]) {
            slot_ = i;
            break;
          }
        }
        plugin_->ask_library(s.library_kind == 3 ? 3 : s.library_kind);
        go(PINS_VIEW);
        return;
      case A_PIN: {
        const Item &it = s.pins[index];
        if (!it.id[0]) {
          act(A_EDIT_PINS, 0);
          slot_ = index;
          return;
        }
        plugin_->play(it, it.k == 'l' ? "liked" : "context");
        return;
      }
      case A_RECENT:
        copy(s.draft, std::string(s.recent[index]));
        plugin_->typed(true);
        go(RESULTS);
        return;
      case A_PLAY_PAUSE:
        if (!s.player[0])
          return;
        tessera::action(is_off(s) ? "media_player.turn_on" : "media_player.media_play_pause", s.player);
        return;
      case A_NEXT:
        if (s.player[0])
          tessera::action("media_player.media_next_track", s.player);
        return;
      case A_PREVIOUS:
        if (s.player[0])
          tessera::action("media_player.media_previous_track", s.player);
        return;
      case A_ROW: {
        if (index < 0 || index >= LIST_ROWS || shown_[index] == nullptr)
          return;
        const Item it = *shown_[index];
        if (view_ == PINS_VIEW) {
          plugin_->pin(slot_, &it);
          slot_ = (slot_ + 1) % PINS;
          return;
        }
        if (view_ == TYPING)
          plugin_->remember_recent(s.draft);
        if (it.k == 't') {
          chosen_ = it;
          go(OPTIONS);
        } else {
          s.head = it;
          plugin_->open_item(it);
          go(DETAIL);
        }
        return;
      }
      case A_FILTER:
        if (s.kind != index) {
          s.kind = static_cast<uint8_t>(index);
          page_ = 0;
          plugin_->typed(true);
        }
        return;
      case A_UP:
        if (page_ > 0)
          page_--;
        return;
      case A_DOWN:
        if (view_ == PINS_VIEW && s.library_more) {
          const int per = std::max(1, list_rows_);
          if ((page_ + 1) * per >= s.library_count) {
            plugin_->ask_library(s.library_kind, s.library_count);
          }
        }
        page_++;  // render keeps the page in range
        return;
      case A_MORE:
        if (view_ == RESULTS)
          plugin_->search_more();
        else if (view_ == DETAIL)
          plugin_->open_item(s.head, s.detail_count);
        page_++;
        return;
      case A_DONE:
        if (view_ == TYPING) {
          if (trimmed(s.draft).size() < 2) {
            if (direct_) {
              tessera::close_card();
              return;
            }
            back();
            return;
          }
          plugin_->remember_recent(s.draft);
          plugin_->typed(true);
          if (direct_) {  // from the tile's Search: Back from the results goes to Home
            direct_ = false;
            depth_ = 1;
            stack_[0] = HOME;
          }
          replace(RESULTS);
          return;
        }
        if (view_ == SPEAKERS_VIEW) {
          bool changed = false;
          for (int i = 0; i < s.sonos_count; i++)
            changed |= s.sonos[i].chosen != s.sonos[i].grouped;
          if (changed)
            plugin_->group_speakers();
        }
        back();
        return;
      case A_CLEAR:
        s.draft[0] = 0;
        plugin_->typed();
        return;
      case A_KEY: {
        static constexpr const char *LETTERS = "qwertyuiopasdfghjklzxcvbnm";
        static constexpr const char *NUMBERS = "1234567890-/:;()&@\".,?!'+=";
        static constexpr const char *SYMBOLS = "[]{}#%^*+=_\\|~<>$&@:;.,?!'";
        const char *keys = numbers_ ? (symbols_ ? SYMBOLS : NUMBERS) : LETTERS;
        char c = keys[index];
        if (!numbers_ && shift_)
          c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        append(c);
        shift_ = false;
        return;
      }
      case A_SPACE:
        append(' ');
        return;
      case A_BACKSPACE: {
        const size_t n = strlen(s.draft);
        if (n > 0) {
          size_t cut = n - 1;
          while (cut > 0 && (static_cast<unsigned char>(s.draft[cut]) & 0xC0) == 0x80)
            cut--;
          s.draft[cut] = 0;
          plugin_->typed();
        }
        return;
      }
      case A_MODE:
        numbers_ = !numbers_;
        symbols_ = false;
        return;
      case A_SHIFT:
        if (numbers_)
          symbols_ = !symbols_;
        else
          shift_ = !shift_;
        return;
      case A_HEAD_PLAY:
        plugin_->play(s.head, "context");
        return;
      case A_HEAD_SHUFFLE:
        plugin_->play(s.head, "shuffle");
        return;
      case A_HEAD_QUEUE:
        plugin_->play(s.head, "queue_album");
        return;
      case A_MIX:
        plugin_->play(chosen_, "mix");
        back();
        return;
      case A_JUST:
        plugin_->play(chosen_, "track");
        back();
        return;
      case A_QUEUE:
        plugin_->play(chosen_, "queue");
        back();
        return;
      case A_ALBUM: {
        if (!chosen_.album[0])
          return;
        Item album{};
        album.k = 'a';
        copy(album.id, std::string(chosen_.album));
        copy(album.cover, std::string(chosen_.cover));
        copy(album.title, std::string(plugin_->text("loading")));
        s.head = album;
        plugin_->open_item(album);
        replace(DETAIL);
        return;
      }
      case A_OTHER_SPEAKER:
        for (int i = 0; i < s.sonos_count; i++)
          s.sonos[i].chosen = s.sonos[i].grouped;
        plugin_->ask_speakers();
        replace(SPEAKERS_VIEW);
        return;
      case A_SLOT:
        slot_ = index;
        return;
      case A_SLOT_CLEAR:
        plugin_->pin(slot_, nullptr);
        return;
      case A_TAB:
        if (s.library_kind != index) {
          page_ = 0;
          plugin_->ask_library(static_cast<uint8_t>(index));
        }
        return;
      case A_ALL_DOWN:
        plugin_->all_volume(-5);
        return;
      case A_ALL_UP:
        plugin_->all_volume(5);
        return;
      case A_SONOS: {
        const int at = speaker_rows_of_[index].index;
        if (at < s.sonos_count) {
          Sonos &sp = s.sonos[at];
          int ticked = 0;
          for (int i = 0; i < s.sonos_count; i++)
            ticked += s.sonos[i].chosen ? 1 : 0;
          if (sp.chosen && ticked == 1)
            return;  // one speaker stays: to stop the music there, choose another
          sp.chosen = !sp.chosen;
        } else if (at - s.sonos_count < s.other_count) {
          plugin_->play_on_other(s.others[at - s.sonos_count].name);
          back();
        }
        return;
      }
      case A_VOL_DOWN:
      case A_VOL_UP: {
        const int at = speaker_rows_of_[index].index;
        if (at < s.sonos_count)
          plugin_->speaker_volume(at, action == A_VOL_UP ? 5 : -5);
        return;
      }
      default:
        return;
    }
  }

  void append(char c) {
    const size_t n = strlen(store_->draft);
    if (n >= DRAFT)
      return;
    store_->draft[n] = c;
    store_->draft[n + 1] = 0;
    plugin_->typed();
  }

  // ---- Members ----


  Store *store_{nullptr};
  Covers covers_;
  int width_{0}, height_{0};
  uint16_t view_{0};
  uint16_t stack_[6]{};
  int depth_{0};
  bool direct_{false};
  int page_{0};
  int row_h_{40}, side_{32};
  int list_top_{0}, list_rows_{0}, shown_count_{0};
  const Item *shown_[LIST_ROWS]{};
  Item chosen_{};
  Item liked_{};
  int slot_{0};

  // Home.
  lv_obj_t *home_hint_{}, *now_icon_{}, *now_title_{}, *now_sub_{}, *play_label_{}, *recent_label_{}, *pins_hint_{};
  lv_obj_t *chips_[CHIPS]{}, *chip_labels_[CHIPS]{};
  int chip_button_[CHIPS]{};
  PinCell pins_[PINS]{};
  int now_h_{0}, now_y_{0}, now_side_{0}, chips_y_{0}, chip_h_{0}, recent_label_y_{0}, pins_y_{0}, pin_h_{0}, pin_side_{0};
  bool show_recent_{true};

  // The field and the kinds.
  lv_obj_t *field_block_{}, *field_text_{}, *clear_{}, *done_{};
  int field_w_{0};
  lv_obj_t *filters_[5]{}, *filter_labels_[5]{};
  int filter_h_{0}, filter_y_{0};
  lv_obj_t *tabs_[4]{}, *tab_labels_[4]{};
  int tab_button_[4]{};

  Row rows_[LIST_ROWS]{};
  lv_obj_t *list_note_{};

  // The footer.
  lv_obj_t *up_{}, *down_{}, *more_{}, *finish_{}, *footer_note_{};
  int footer_y_{0};

  // The keyboard.
  lv_obj_t *key_labels_[26]{}, *mode_label_{}, *shift_label_{}, *shift_block_{};
  char shift_glyph_[16]{};
  bool shift_{false}, numbers_{false}, symbols_{false};
  int kb_y_{0};

  // The head of an album, a playlist, an artist, a song.
  lv_obj_t *head_icon_{}, *head_frame_{}, *head_kind_{}, *head_title_{}, *head_sub_{};
  lv_obj_t *head_play_{}, *head_shuffle_{}, *head_queue_{}, *head_queue_label_{};
  lv_obj_t *head_play_label_{}, *head_shuffle_label_{};
  int head_play_button_{0}, head_shuffle_button_{0};
  int head_side_{0}, head_keys_y_{0};
  lv_obj_t *option_subs_[3]{};
  lv_obj_t *go_album_{};

  // Speakers.
  lv_obj_t *all_value_{};
  SpeakerRow speaker_rows_of_[LIST_ROWS]{};
  int speakers_top_{0}, speaker_h_{0}, speaker_rows_{0};

  // Pins.
  lv_obj_t *slots_[PINS]{}, *slot_labels_[PINS]{};
};

class MusicCard : public tessera::Card {
 public:
  explicit MusicCard(SpotifySearch *plugin) : view_(plugin) {}
  void open(const tessera::CardContext &c) override { view_.open(c.parent, c.width, c.height); }
  void on_state(JsonObjectConst data) override { view_.on_state(data); }
  void on_tick(uint32_t now) override { view_.on_tick(now); }
  void on_theme() override { view_.on_theme(); }
  // Plugin API 0.31 asks this; no `override`, so the plugin also builds on a core without it.
  bool tap_repeats() { return view_.tap_repeats(); }
  void on_tap() override { view_.on_tap(); }
  bool on_back() override { return view_.on_back(); }

 private:
  MusicView view_;
};

// ---- The tile ----------------------------------------------------------------------------------------------------
// What plays (its cover, the song, the artist and the speaker), play or pause, next, and Search. A tall tile also
// shows the four pins: a tap plays one. A tap anywhere else opens the card.

enum TileAction : uint8_t { T_SEARCH, T_PLAY_PAUSE, T_NEXT, T_PIN, T_OPEN };

class PlayerTile : public tessera::Tile, public Canvas {
 public:
  explicit PlayerTile(SpotifySearch *plugin) : Canvas(plugin) {}

  void create(const tessera::TileContext &c) override {
    parent_ = c.parent;
    width_ = c.width;
    height_ = c.height;
    tile_ = c.tile;
    copy(name_, std::string(c.name));
    store_ = &plugin_->store();
    store_->tile = c.tile;
    copy(store_->player, std::string(c.entity));
    metrics();
    const int key_h = std::max(tui::mm(9), bar_h_);
    const int keys_y = height_ - key_h;
    // The cover and the words.
    pins_ = c.full || c.rows >= 3;
    int top_h = pins_ ? std::min(height_ / 2 - key_h / 2, std::max(tui::mm(18), height_ / 3)) : keys_y - gap_;
    side_ = std::max(1, std::min(top_h, width_ * 2 / 5));
    if (tui::pictures()) {
      cover_ = tui::picture(parent_);
      lv_obj_set_pos(cover_, 0, 0);
      lv_obj_set_size(cover_, side_, side_);
      lv_obj_set_style_radius(cover_, std::max(2, side_ / 10), 0);
    }
    icon_ = add_line(1, Font::ICON, theme::MUTED, 0, (side_ - tui::line_height(Font::ICON)) / 2, side_);
    lv_obj_set_style_text_align(icon_, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(icon_, tui::icon(ICON_MUSIC));
    const int tx = side_ + pad_ * 2;
    const int tw = width_ - tx;
    title_ = tui::text(parent_, Font::TITLE, theme::INK);
    lv_obj_set_pos(title_, tx, 0);
    lv_obj_set_size(title_, std::max(1, tw), title_h_ * 2);
    parts_.push_back({title_, 1, theme::INK, ROLE, false});
    artist_ = add_line(1, Font::BODY, theme::INK_SOFT, tx, title_h_ * 2, tw);
    source_ = add_line(1, Font::BODY, theme::MUTED, tx, title_h_ * 2 + body_h_, tw);
    // Search, play or pause, next.
    const int round_w = std::max(tui::mm(9), key_h);
    add_button(1, T_SEARCH, 0, 0, keys_y, width_ - round_w * 2, key_h, plugin_->text("search"), TRACK, theme::INK,
               Font::BODY_LARGE, true);
    add_button(1, T_PLAY_PAUSE, 0, width_ - round_w * 2, keys_y, round_w, key_h, "", BLUE, theme::ON_ACCENT,
               Font::ICON_SMALL, true, &play_label_);
    add_button(1, T_NEXT, 0, width_ - round_w, keys_y, round_w, key_h, tui::icon(ICON_NEXT), PLAIN, theme::INK,
               Font::ICON_SMALL);
    // The pins, two by two, between the words and the keys.
    if (pins_) {
      const int y0 = side_ + gap_ * 2;
      const int room = keys_y - gap_ - y0;
      cell_h_ = std::max(key_line_ + gap_ * 2, std::min(room / 2, std::max(tui::mm(11), title_h_ + gap_ * 3)));
      const int cell_w = width_ / 2;
      pin_side_ = cell_h_ - gap_ * 3;
      for (int i = 0; i < PINS; i++) {
        Cell &p = cells_[i];
        p.x = (i % 2) * cell_w;
        p.y = y0 + (i / 2) * cell_h_;
        p.block = add_block(1, p.x, p.y, cell_w - gap_, cell_h_ - gap_, SOFT, true);
        lv_obj_set_style_radius(p.block, gap_ * 2, 0);
        p.icon = add_line(1, Font::ICON_SMALL, theme::MUTED, p.x + gap_, p.y + (cell_h_ - gap_ - icon_h_) / 2, pin_side_);
        lv_obj_set_style_text_align(p.icon, LV_TEXT_ALIGN_CENTER, 0);
        const int px = p.x + gap_ + pin_side_ + pad_;
        p.title = add_line(1, Font::TITLE, theme::INK, px, p.y + (cell_h_ - gap_ - title_h_) / 2,
                           cell_w - gap_ - (px - p.x) - gap_);
        add_tap(1, T_PIN, i, p.x, p.y, cell_w, cell_h_, p.block);
        if (tui::pictures()) {
          p.place = tui::picture(parent_);
          lv_obj_set_pos(p.place, p.x + gap_, p.y + (cell_h_ - gap_ - pin_side_) / 2);
          lv_obj_set_size(p.place, pin_side_, pin_side_);
          lv_obj_set_style_radius(p.place, std::max(2, pin_side_ / 10), 0);
          visible(p.place, false);
        }
      }
    }
    refresh();
  }

  void on_state(JsonObjectConst data) override {
    read_player(*store_, data);
    refresh();
  }
  void on_tick(uint32_t) override { refresh(); }
  void on_theme() override {
    paint_all();
    refresh();
  }
  void on_picture(lv_obj_t *place, tessera::PictureState state) override {
    if (place == cover_) {
      cover_shown_ = state == tessera::PictureState::SHOWN;
      visible(icon_, !cover_shown_);
    }
  }

  void on_tap() override {
    const Button *b = hit(tessera::tap_point(), 1);
    Store &s = *store_;
    if (b != nullptr) {
      switch (b->action) {
        case T_SEARCH:
          s.open_view = TYPING;
          open();
          return;
        case T_PLAY_PAUSE:
          if (s.player[0])
            tessera::action(is_off(s) ? "media_player.turn_on" : "media_player.media_play_pause", s.player);
          return;
        case T_NEXT:
          if (s.player[0])
            tessera::action("media_player.media_next_track", s.player);
          return;
        case T_PIN: {
          const Item &it = s.pins[b->index];
          if (it.id[0]) {
            plugin_->play(it, it.k == 'l' ? "liked" : "context");
            return;
          }
          break;
        }
        default:
          break;
      }
    }
    s.open_view = HOME;
    open();
  }

 private:
  void open() {
    tessera::open_card(plugin_->plugin_id(), "music", store_->player, tile_,
                       name_[0] ? std::string(name_) : plugin_->text("title"));
  }

  void refresh() {
    Store &s = *store_;
    std::string title = s.title, artist = s.artist;
    if (!s.player[0]) {
      title = plugin_->text("choose_player");
      artist.clear();
    } else if (is_off(s) || !title[0]) {
      title = plugin_->text("nothing_playing");
      artist = plugin_->text("tap_play");
    }
    tui::set_text(title_, title);
    tui::set_text(artist_, artist);
    std::string source = (!is_off(s) && s.source[0]) ? std::string(s.source) : std::string();
    if (s.note[0] && esphome::millis() < s.note_until)
      source = s.note;
    tui::set_text(source_, source);
    tui::set_text(play_label_, tui::icon(is_playing(s) ? ICON_PAUSE : ICON_PLAY));
    const bool want = s.player[0] && !is_off(s) && s.title[0];
    if (cover_ != nullptr)
      tui::set_picture(cover_, want ? std::string("cover:") + s.player : std::string());
    visible(icon_, !(want && cover_shown_));
    if (pins_) {
      for (int i = 0; i < PINS; i++) {
        Cell &p = cells_[i];
        const Item &it = s.pins[i];
        const bool used = it.id[0] != 0;
        tui::set_text(p.title, used ? std::string(it.title) : tessera::format(plugin_->text("empty_place"), i + 1));
        recolor(p.title, used ? theme::INK : theme::MUTED);
        const bool pic = used && p.place != nullptr && it.cover[0];
        if (p.place != nullptr) {
          visible(p.place, pic);
          tui::set_picture(p.place, pic ? cover_url(it) : std::string());
        }
        visible(p.icon, !pic);
        tui::set_text(p.icon, tui::icon(used ? icon_of(it.k) : ICON_PLUS));
      }
    }
  }

  struct Cell {
    lv_obj_t *block, *icon, *title, *place;
    int x, y;
  };

  Store *store_{nullptr};
  int width_{0}, height_{0}, tile_{-1}, side_{1}, cell_h_{0}, pin_side_{0};
  char name_[48]{};
  bool pins_{false}, cover_shown_{false};
  lv_obj_t *cover_{nullptr}, *icon_{nullptr}, *title_{nullptr}, *artist_{nullptr}, *source_{nullptr};
  lv_obj_t *play_label_{nullptr};
  Cell cells_[PINS]{};
};

// ---- The plugin --------------------------------------------------------------------------------------------------

void SpotifySearch::setup() {
  store_ = new Store();
  add_tile("player", [this]() { return new PlayerTile(this); });
  add_card("music", [this]() { return new MusicCard(this); }, true);
}

void SpotifySearch::on_ready() {
  ready_ = true;
  ready_at_ = esphome::millis();
}

uint32_t SpotifySearch::pause_ms() const {
  static const uint32_t MS[3] = {300, 600, 1000};
  return MS[pause_choice()];
}

int SpotifySearch::pause_choice() const {
  if (pause_ != nullptr && pause_->active_index().has_value())
    return static_cast<int>(std::min<size_t>(*pause_->active_index(), 2));
  return 1;
}

void SpotifySearch::set_pause_choice(int index) {
  if (pause_ == nullptr || index < 0 || index > 2)
    return;
  pause_->make_call().set_index(static_cast<size_t>(index)).perform();
}

void SpotifySearch::set_show_explicit(bool on) {
  if (explicit_ == nullptr)
    return;
  if (on)
    explicit_->turn_on();
  else
    explicit_->turn_off();
  tessera::refresh();
}

void SpotifySearch::remember(uint32_t re, What what) {
  Pending &slot = pending_[next_pending_++ % PENDING];
  slot.re = re;
  slot.what = what;
}

bool SpotifySearch::send(const char *script, JsonDocument &data, What what) {
  if (store_->player[0])
    data["player"] = std::string(store_->player);
  JsonDocument request;
  request["ask"] = std::string("call_service:") + script;
  request["data"] = data.as<JsonObjectConst>();
  const uint32_t re = tessera::send(this, request.as<JsonObjectConst>());
  if (re == 0)
    return false;
  remember(re, what);
  return true;
}

void SpotifySearch::typed(bool now) {
  Store &s = *store_;
  const std::string q = trimmed(s.draft);
  if (q.size() < 2) {
    due_ = false;
    s.row_count = 0;
    s.more = false;
    s.search = IDLE;
    s.shown_query[0] = 0;
    tessera::refresh();
    return;
  }
  if (q == s.shown_query && s.kind == s.shown_kind && s.search == DONE && !now)
    return;
  due_ = true;
  due_at_ = esphome::millis() + (now ? 0 : pause_ms());
}

void SpotifySearch::send_search(int offset, bool more) {
  Store &s = *store_;
  const std::string q = trimmed(s.draft);
  JsonDocument data;
  data["q"] = q;
  data["type"] = KINDS[s.kind < 5 ? s.kind : 0];
  data["offset"] = offset;
  if (!send(FIND_SCRIPT, data, more ? FIND_MORE : FIND)) {
    s.search = FAILED;
    return;
  }
  in_flight_ = true;
  sent_at_ = esphome::millis();
  copy(sent_query_, q);
  sent_kind_ = s.kind;
  if (!more)
    s.search = ASKING;
}

void SpotifySearch::search_more() {
  Store &s = *store_;
  if (!s.more || in_flight_ || s.row_count >= MAX_ROWS)
    return;
  send_search(s.row_count, true);
}

void SpotifySearch::open_item(const Item &item, int offset) {
  Store &s = *store_;
  if (item.k != 'a' && item.k != 'p' && item.k != 'r')
    return;
  if (offset == 0) {
    s.detail_count = 0;
    s.detail_more = false;
    s.detail_hidden = false;
  }
  if (offset >= DETAIL_ROWS)
    return;
  JsonDocument data;
  data["k"] = std::string(1, item.k);
  data["u"] = std::string(item.id);
  data["offset"] = offset;
  s.opening = send(OPEN_SCRIPT, data, offset > 0 ? OPEN_MORE : OPEN) ? ASKING : FAILED;
  tessera::refresh();
}

void SpotifySearch::ask_library(uint8_t kind, int offset) {
  Store &s = *store_;
  if (offset == 0) {
    s.library_kind = kind;
    s.library_count = 0;
    s.library_more = false;
  }
  if (kind > 2) {
    s.library_ask = DONE;
    tessera::refresh();
    return;
  }
  if (offset >= LIBRARY_ROWS)
    return;
  JsonDocument data;
  data["k"] = LIBRARY_KINDS[kind];
  data["offset"] = offset;
  s.library_ask = send(LIBRARY_SCRIPT, data, offset > 0 ? LIBRARY_MORE : LIBRARY) ? ASKING : FAILED;
  tessera::refresh();
}

void SpotifySearch::ask_pins() {
  if (!ready_)
    return;
  JsonDocument data;
  pins_at_ = esphome::millis();  // also when it could not be sent: the next try comes with the next round
  send(PINS_SCRIPT, data, PINS_ASK);
}

void SpotifySearch::ask_speakers() {
  Store &s = *store_;
  JsonDocument data;
  s.speakers = send(SPEAKERS, data, SPEAKERS_ASK) ? ASKING : FAILED;
  tessera::refresh();
}

void SpotifySearch::say(const std::string &words, uint32_t ms) {
  copy(store_->note, words);
  store_->note_until = esphome::millis() + ms;
  tessera::refresh();
}

void SpotifySearch::play(const Item &item, const char *how) {
  Store &s = *store_;
  JsonDocument fields;
  if (s.player[0])
    fields["player"] = std::string(s.player);
  fields["mode"] = how;
  fields["k"] = std::string(1, item.k);
  fields["u"] = std::string(item.id);
  if (strcmp(how, "mix") == 0)
    fields["artist"] = std::string(item.sub);
  if (!tessera::action(PLAY, "", fields)) {
    say(text("not_sent"));
    return;
  }
  const bool queued = strcmp(how, "queue") == 0 || strcmp(how, "queue_album") == 0;
  say(text(queued ? "queued" : strcmp(how, "mix") == 0 ? "mix_started" : "playing"));
}

void SpotifySearch::pin(int slot, const Item *item) {
  Store &s = *store_;
  if (slot < 0 || slot >= PINS)
    return;
  JsonDocument fields;
  fields["slot"] = slot + 1;
  if (item != nullptr) {
    s.pins[slot] = *item;
    fields["k"] = std::string(1, item->k);
    fields["u"] = std::string(item->id);
    fields["t"] = std::string(item->title);
    fields["s"] = std::string(item->sub);
    fields["i"] = std::string(item->cover);
  } else {
    memset(&s.pins[slot], 0, sizeof(Item));
    fields["u"] = "";
  }
  s.pins_known = true;
  if (!tessera::action(PIN, "", fields))
    say(text("not_sent"));
  tessera::refresh();
}

void SpotifySearch::group_speakers() {
  Store &s = *store_;
  JsonDocument fields;
  if (s.player[0])
    fields["player"] = std::string(s.player);
  fields["op"] = "group";
  JsonArray members = fields["members"].to<JsonArray>();
  for (int i = 0; i < s.sonos_count; i++) {
    if (s.sonos[i].chosen)
      members.add(std::string(s.sonos[i].entity));
  }
  if (members.size() == 0)
    return;
  if (tessera::action(SPEAKER, "", fields)) {
    for (int i = 0; i < s.sonos_count; i++)
      s.sonos[i].grouped = s.sonos[i].chosen;
    say(text("grouping"));
  } else {
    say(text("not_sent"));
  }
  speakers_again_at_ = esphome::millis() + 4000;
}

void SpotifySearch::play_on_other(const char *name) {
  Store &s = *store_;
  JsonDocument fields;
  if (s.player[0])
    fields["player"] = std::string(s.player);
  fields["op"] = "other";
  fields["device"] = std::string(name);
  if (tessera::action(SPEAKER, "", fields)) {
    for (int i = 0; i < s.other_count; i++)
      s.others[i].active = strcmp(s.others[i].name, name) == 0;
    for (int i = 0; i < s.sonos_count; i++)
      s.sonos[i].grouped = s.sonos[i].chosen = false;
    say(tessera::fill(text("moving_to"), "speaker", name));
  } else {
    say(text("not_sent"));
  }
  speakers_again_at_ = esphome::millis() + 4000;
}

void SpotifySearch::all_volume(int step) {
  Store &s = *store_;
  JsonDocument fields;
  if (s.player[0])
    fields["player"] = std::string(s.player);
  fields["op"] = "all";
  fields["step"] = step;
  if (!tessera::action(SPEAKER, "", fields))
    return;
  bool any = false;
  for (int i = 0; i < s.sonos_count; i++) {
    if (s.sonos[i].grouped) {
      s.sonos[i].volume = std::max(0, std::min(100, s.sonos[i].volume + step));
      any = true;
    }
  }
  if (!any && s.player_volume >= 0)
    s.player_volume = std::max(0, std::min(100, s.player_volume + step));
  speakers_again_at_ = esphome::millis() + 3000;
}

void SpotifySearch::speaker_volume(int index, int step) {
  Store &s = *store_;
  if (index < 0 || index >= s.sonos_count)
    return;
  Sonos &sp = s.sonos[index];
  sp.volume = std::max(0, std::min(100, sp.volume + step));
  JsonDocument fields;
  fields["volume_level"] = sp.volume / 100.0f;
  tessera::action("media_player.volume_set", sp.entity, fields);
  speakers_again_at_ = esphome::millis() + 3000;
}

void SpotifySearch::remember_recent(const char *words) {
  const std::string q = trimmed(words);
  if (q.size() < 2)
    return;
  Store &s = *store_;
  int at = RECENT - 1;
  for (int i = 0; i < RECENT; i++) {
    if (strcasecmp(s.recent[i], q.c_str()) == 0) {
      at = i;
      break;
    }
  }
  for (int i = at; i > 0; i--)
    memcpy(s.recent[i], s.recent[i - 1], DRAFT);
  copy(s.recent[0], q);
}

void SpotifySearch::clear_recent() {
  memset(store_->recent, 0, sizeof store_->recent);
  tessera::refresh();
}

void SpotifySearch::on_interval(uint32_t now_ms) {
  if (!ready_ || store_ == nullptr)
    return;
  // An answer that never came frees the line again.
  if (in_flight_ && now_ms - sent_at_ > ANSWER_WAIT_MS) {
    in_flight_ = false;
    if (store_->search == ASKING)
      store_->search = FAILED;
    tessera::refresh();
  }
  if (due_ && !in_flight_ && static_cast<int32_t>(now_ms - due_at_) >= 0) {
    due_ = false;
    send_search(0, false);
  }
  const uint32_t pins_every = store_->pins_known ? PINS_EVERY_MS : 30000;  // until the first answer, every half minute
  if (now_ms - ready_at_ > 3000 && (pins_at_ == 0 || now_ms - pins_at_ > pins_every))
    ask_pins();
  if (speakers_again_at_ != 0 && static_cast<int32_t>(now_ms - speakers_again_at_) >= 0) {
    speakers_again_at_ = 0;
    ask_speakers();
  }
}

void SpotifySearch::on_message(JsonObjectConst message) {
  const uint32_t re = message["re"] | 0u;
  What what = NOTHING;
  for (Pending &slot : pending_) {
    if (slot.re != 0 && slot.re == re) {
      what = slot.what;
      slot.re = 0;
    }
  }
  if (what == NOTHING)
    return;
  Store &s = *store_;
  const bool ok = message["ok"] | false;
  JsonObjectConst result = message["result"];

  switch (what) {
    case FIND:
    case FIND_MORE: {
      in_flight_ = false;
      JsonObjectConst a = ok ? answer_with(result, "r") : JsonObjectConst();
      if (a.isNull()) {
        if (what == FIND)
          s.search = FAILED;
        break;
      }
      const std::string q = as_text(a["q"]);
      const std::string now = trimmed(s.draft);
      if (what == FIND) {
        s.row_count = 0;
        copy(s.shown_query, q);
        s.shown_kind = sent_kind_;
      }
      for (JsonVariantConst row : a["r"].as<JsonArrayConst>()) {
        if (s.row_count >= MAX_ROWS)
          break;
        read_item(row, s.rows[s.row_count]);
        if (s.rows[s.row_count].id[0])
          s.row_count++;
      }
      s.more = as_number(a["m"]) != 0;
      s.search = DONE;
      // What was typed changed while this was on its way: search again at once.
      if (now.size() >= 2 && (now != std::string(sent_query_) || s.kind != sent_kind_)) {
        due_ = true;
        due_at_ = esphome::millis();
      }
      break;
    }
    case OPEN:
    case OPEN_MORE: {
      JsonObjectConst a = ok ? answer_with(result, "r") : JsonObjectConst();
      if (a.isNull()) {
        s.opening = FAILED;
        break;
      }
      if (as_text(a["u"]) != s.head.id)
        break;  // another one opened since
      // An album says its own name, artists and cover (it may have been opened from one of its songs).
      JsonObjectConst head = a["h"];
      if (!head.isNull() && !as_text(head["t"]).empty()) {
        copy(s.head.title, as_text(head["t"]));
        copy(s.head.sub, as_text(head["s"]));
        if (!as_text(head["i"]).empty())
          copy(s.head.cover, as_text(head["i"]));
      }
      for (JsonVariantConst row : a["r"].as<JsonArrayConst>()) {
        if (s.detail_count >= DETAIL_ROWS)
          break;
        Item &it = s.detail[s.detail_count];
        read_item(row, it);
        if (!it.id[0])
          continue;
        if (!it.cover[0] && s.head.k == 'a')
          copy(it.cover, std::string(s.head.cover));
        s.detail_count++;
      }
      s.detail_more = as_number(a["m"]) != 0;
      s.detail_hidden = as_number(a["x"]) != 0 && s.detail_count == 0;
      s.opening = DONE;
      break;
    }
    case LIBRARY:
    case LIBRARY_MORE: {
      JsonObjectConst a = ok ? answer_with(result, "r") : JsonObjectConst();
      if (a.isNull()) {
        s.library_ask = FAILED;
        break;
      }
      if (as_text(a["k"]) != LIBRARY_KINDS[s.library_kind < 3 ? s.library_kind : 0])
        break;
      for (JsonVariantConst row : a["r"].as<JsonArrayConst>()) {
        if (s.library_count >= LIBRARY_ROWS)
          break;
        read_item(row, s.library[s.library_count]);
        if (s.library[s.library_count].id[0])
          s.library_count++;
      }
      s.library_more = as_number(a["m"]) != 0;
      s.library_ask = DONE;
      break;
    }
    case PINS_ASK: {
      JsonObjectConst a = ok ? answer_with(result, "p") : JsonObjectConst();
      if (a.isNull())
        break;
      int i = 0;
      for (JsonVariantConst row : a["p"].as<JsonArrayConst>()) {
        if (i >= PINS)
          break;
        read_item(row, s.pins[i]);
        if (!s.pins[i].id[0])
          memset(&s.pins[i], 0, sizeof(Item));
        i++;
      }
      for (; i < PINS; i++)
        memset(&s.pins[i], 0, sizeof(Item));
      s.pins_known = true;
      break;
    }
    case SPEAKERS_ASK: {
      JsonObjectConst a = ok ? answer_with(result, "s") : JsonObjectConst();
      if (a.isNull()) {
        s.speakers = FAILED;
        break;
      }
      // Keep what was ticked and not yet sent.
      bool kept[SONOS]{};
      char kept_entity[SONOS][52]{};
      const int before = s.sonos_count;
      for (int i = 0; i < before; i++) {
        kept[i] = s.sonos[i].chosen != s.sonos[i].grouped;
        memcpy(kept_entity[i], s.sonos[i].entity, sizeof kept_entity[i]);
      }
      Sonos old[SONOS];
      memcpy(old, s.sonos, sizeof old);
      s.sonos_count = 0;
      for (JsonVariantConst row : a["s"].as<JsonArrayConst>()) {
        if (s.sonos_count >= SONOS)
          break;
        JsonObjectConst o = row.as<JsonObjectConst>();
        Sonos &sp = s.sonos[s.sonos_count];
        memset(&sp, 0, sizeof sp);
        copy(sp.entity, as_text(o["e"]));
        copy(sp.name, as_text(o["n"]));
        sp.volume = static_cast<int>(as_number(o["v"]));
        sp.grouped = as_number(o["g"]) != 0;
        sp.chosen = sp.grouped;
        for (int i = 0; i < before; i++) {
          if (kept[i] && strcmp(kept_entity[i], sp.entity) == 0)
            sp.chosen = old[i].chosen;
        }
        if (sp.entity[0])
          s.sonos_count++;
      }
      s.other_count = 0;
      for (JsonVariantConst row : a["o"].as<JsonArrayConst>()) {
        if (s.other_count >= OTHERS)
          break;
        JsonObjectConst o = row.as<JsonObjectConst>();
        Other &ot = s.others[s.other_count];
        copy(ot.name, as_text(o["n"]));
        ot.active = as_number(o["a"]) != 0;
        if (ot.name[0])
          s.other_count++;
      }
      copy(s.current, as_text(a["c"]));
      s.player_volume = a["pv"].isNull() ? -1 : static_cast<int>(as_number(a["pv"]));
      s.speakers = DONE;
      break;
    }
    default:
      break;
  }
  tessera::refresh();
}

// Rows on the screen's own settings page.
bool SpotifySearch::settings(tessera::SettingsPage &page) {
  if (pause_ != nullptr)
    page.choice(text("setting_pause"), {text("pause_short"), text("pause_normal"), text("pause_long")},
                [this] { return pause_choice(); }, [this](int index) { set_pause_choice(index); });
  if (explicit_ != nullptr)
    page.toggle(text("setting_explicit"), [this] { return show_explicit(); },
                [this](bool on) { set_show_explicit(on); });
  page.action(text("clear_recent"), "\U000F0156", [this] { clear_recent(); });
  return true;
}

}  // namespace spotify_search
}  // namespace esphome
