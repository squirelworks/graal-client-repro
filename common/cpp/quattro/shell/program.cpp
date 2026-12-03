#include "program.hpp"

#include "../draw/ui_font.hpp"
#include "../net/gtypes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include <zlib.h>

namespace Quattro::Shell {

namespace {

bool read_file(const std::string& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return true;
}

std::string lower_name(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// A file under `root` by its name, any case, in any folder below it.
std::string find_below(const std::string& root, const std::string& name) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const std::string want = lower_name(name);
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec) && lower_name(it->path().filename().string()) == want) return it->path().string();
  }
  return {};
}

// The build's label without the platform ("6.03r7").
std::string short_label(const std::string& label) { return label.substr(0, label.find(' ')); }

}  // namespace

Program::Program(const Net::BuildProfile& profile, Options opt, Draw::Window& window)
    : profile_(profile),
      opt_(std::move(opt)),
      window_(window),
      session_(profile, {}),
      item_keys_(profile.carry_sprite_after, profile.carry_still_after),
      scripts_(profile.gs2_engine == 42   ? gs2::Profile::Engine42
               : profile.gs2_engine == 50 ? gs2::Profile::Engine50
                                          : gs2::Profile::Engine600),
      canvas_(opt_.width, opt_.height),
      run_start_(std::filesystem::file_time_type::clock::now()) {
  Net::Session::Events ev;
  ev.connecting = [this](const std::string& name, const std::string& addr) {
    cancel_chat_input();
    gani_requests_.clear();
    if (log) log("connecting to " + name + " (" + addr + ")");
  };
  ev.connect_failed = [this](const std::string& why) {
    if (log) log("connect failed: " + why);
  };
  ev.note = [this](const std::string& line) {
    if (log) log(line);
  };
  ev.disconnected = [this](const std::string& why) {
    if (log) log("disconnected: " + why);
    cancel_chat_input();
    unlist_all();
    if (disconnected) disconnected(why);
  };
  ev.message = [this](int id, std::string_view body) { on_message(id, body); };
  session_.set_events(std::move(ev));
  world_.lobby_tiles = profile_.login_draws_tiles;
  world_.chest_boxes = profile_.draws_chests;
  world_.player_chat = profile_.v4_scripts;
  world_.v6_texts = !profile_.v4_scripts;  // 5.24 on: the 6.x text style
  me_.nickname = opt_.nickname.empty() ? "unknown" : opt_.nickname;  // the lab's 6.03r7 sent "unknown" with no nickname set
  me_.language = opt_.language;
  scripts_.set_send([this](int id, std::string_view body) { return session_.connection().send(id, body); });
  // 3.153 to 5.12: weapons as bytecode on 132 and 193, cached in <assets>/weblevels/weapons.
  scripts_.set_v4_scripts(profile_.v4_scripts, opt_.assets.empty() ? std::string() : opt_.assets + "/weblevels");
  scripts_.on_log = [this](const std::string& s) {
    if (log) log(s);
  };
  register_weapon_commands();
  register_script_commands();
  if (profile_.v4_scripts) {
    register_npc_commands();
    scripts_.npc_id_of = [this](const gs2::Var* v) { return npc_of(v); };
  }
  world_.player.x = 30;
  world_.player.y = 30;
  std::vector<std::string> asset_folders;
  for (const auto& root : roots())
    for (auto& d : Draw::asset_dirs(root)) asset_folders.push_back(std::move(d));
  assets_ = std::make_unique<Draw::Assets>(std::move(asset_folders));
  renderer_.set_assets(assets_.get());
  hud_ = std::make_unique<Draw::Hud>(assets_.get());
  gui_ = std::make_unique<GuiHost>(scripts_.machine());
  gui_->screen().setSize(opt_.width, opt_.height);
  std::vector<std::string> dirs;
  if (!opt_.assets.empty())
    for (const char* sub : {"", "/gui", "/images", "/levels", "/levels/images"}) dirs.push_back(opt_.assets + sub);
  painter_ = std::make_unique<CanvasPainter>(canvas_, dirs);
  painter_->on_engine_control = [this](const gs2::gui::Control& c, const gs2::gui::Rect& r) {
    const std::string t = lower_name(c.type());
    if (t == "guishowimgctrl") {
      draw_showimg_ctrl(c, r);
      return;
    }
    // The playfield: the world passes inside the control's rectangle.
    if (t != "guigraalctrl") return;
    canvas_.push_clip({r.x, r.y, r.w, r.h});
    renderer_.draw(canvas_, world_, Draw::follow(world_, canvas_.width(), canvas_.height()),
                   [this](const std::string& name) { passes_.push_back(name); });
    draw_show_images(false);
    // Day/night below the HUD (drawaslight sits above this tint).
    canvas_.multiply_tint({r.x, r.y, r.w, r.h}, screen_effect_[0], screen_effect_[1], screen_effect_[2],
                          screen_effect_[3]);
    draw_hud();
    draw_show_images(true);
    draw_sign();
    canvas_.pop_clip();
  };
  if (!opt_.program.empty()) {
    std::string err;
    int n = gui_->load_start_scripts(opt_.program, err);
    if (log) log(n ? "start scripts: " + std::to_string(n) : err);
  }

  load_tile_sheet();
  std::string table, err;
  for (const auto& root : roots()) {
    if (!read_file(root + "/arrays.dat", table)) continue;
    if (!World::read_arrays_dat(table, tile_types_, err) && log) log(err);
    World::read_object_tables(table, object_tables_);
    break;
  }
}

std::vector<std::string> Program::roots() const {
  std::vector<std::string> out;
  if (!opt_.assets.empty()) out.push_back(opt_.assets);
  for (const auto& r : opt_.asset_roots)
    if (!r.empty()) out.push_back(r);
  return out;
}

bool Program::load_tile_sheet() {
  std::vector<std::uint8_t> bytes;
  std::string err;
  Draw::Image sheet;
  // 4.x and 5.x installs keep the sheet in levels/tiles/ (docs/assets.md);
  // a downloaded one lands in levels/images/downloads/.
  for (const auto& root : roots())
    for (const char* rel : {"/pics1.png", "/levels/pics1.png", "/levels/tiles/pics1.png",
                            "/levels/images/downloads/pics1.png"}) {
      if (Torque::Gui::read_file(root + rel, bytes, err) && Torque::Gui::decode_png(bytes, sheet, err)) {
        sheets_[""] = sheet;  // the default when no addtiledef matches
        renderer_.set_tile_sheet(std::move(sheet));
        return true;
      }
    }
  return false;
}

void Program::want_file(const std::string& name) {
  if (!Draw::safe_file_name(name)) return;
  if (!asked_.insert(lower_name(name)).second) return;
  session_.connection().send(23, name);  // PLI_WANTFILE
  if (log) log("asking for " + name);
}

void Program::ask_file(const std::string& name) {
  if (!Draw::safe_file_name(name)) return;
  session_.connection().send(23, name);  // PLI_WANTFILE
  if (log) log("asking for " + name);
}

void Program::ask_for_missing() {
  // The real 5.x clients ask with 23 for a file they do not have (the
  // lab's 5.12 asked for its fonts, steps2.wav and push.gani so,
  // graal-decompile lab-v5v6 proxy logs); the tile sheet is asked for the
  // same way when no folder has it (a rebuild choice: the logs do not show
  // how a fresh 5.12 install gets pics1.png).
  if (!renderer_.has_tile_sheet()) want_file("pics1.png");
  auto images = [this](const World::Player& p) {
    for (const std::string* n : {&p.head, &p.body, &p.sword_image, &p.shield_image})
      if (!n->empty() && n->find('.') != std::string::npos && !assets_->image(*n)) want_file(*n);
  };
  // Server NPCs' images, as the lab's real 4.04r2 asked for block.png.
  for (const auto& [id, n] : npcs_)
    for (const std::string* f : {&n.image, &n.head, &n.body})
      if (!f->empty() && f->find('.') != std::string::npos && !assets_->image(*f)) want_file(*f);
  if (profile_.cold_gani_requests && !me_.gani.empty()) {
    // Prop 10 may include animation parameters, e.g. shoot,wbow1.png.
    // They remain in player state but are not part of the requested file.
    std::string name = lower_name(me_.gani.substr(0, me_.gani.find(',')));
    if (name.size() > 5 && name.substr(name.size() - 5) == ".gani") name.resize(name.size() - 5);
    if (Draw::safe_file_name(name + ".gani") && !assets_->gani(name) && assets_->missing_gani_file(name) &&
        gani_requests_.insert(name).second) {
      asked_.insert(name + ".gani");
      session_.connection().send(23, name + ".gani");
      session_.connection().send(157, Net::gint5(0) + name);
    }
  }
  images(me_);
  for (const auto& [pid, o] : others_) images(o);
}

namespace {

bool is_login_name(const std::string& name) { return lower_name(name).rfind("login", 0) == 0; }

}  // namespace

std::string Program::package_dir(const std::string& server) {
  // The Login copy sits in updatepackages/; a game server's in a folder
  // named for it, a space as %032 (Lab%032Server, the 4.04r2 live run).
  // Other characters outside letters, digits, '-', '_' and '.' are written
  // the same way (rebuild reading).
  if (server.empty() || is_login_name(server)) return "updatepackages";
  std::string out = "updatepackages/";
  for (unsigned char c : server) {
    if (std::isalnum(c) || c == '-' || c == '_' || (c == '.' && out.back() != '.')) {
      out += static_cast<char>(c);
    } else {
      char buf[8];
      std::snprintf(buf, sizeof buf, "%%%03u", static_cast<unsigned>(c));
      out += buf;
    }
  }
  return out;
}

std::string Program::package_path(const std::string& server) const {
  return opt_.assets + "/" + package_dir(server) + "/basepackage.gupd";
}

void Program::ask_update_packages() {
  // basepackage.gupd twice: 47 with the CRC-32 of a copy cached before
  // this run, else 23 (a copy saved during the run is not checked).
  std::string body = "basepackage.gupd";
  int id = 23;
  if (!opt_.assets.empty()) {
    std::error_code ec;
    const std::string path = package_path(session_.server_name());
    auto when = std::filesystem::last_write_time(path, ec);
    std::string data;
    if (!ec && when < run_start_ && read_file(path, data)) {
      const auto crc = crc32(0L, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size()));
      id = 47;
      body = Net::gint5(static_cast<uint64_t>(crc)) + body;
    }
  }
  asked_.insert("basepackage.gupd");
  for (int i = 0; i < 2; ++i) session_.connection().send(id, body);
  // bigmap.txt once per run, on the Login session only (4.04r2).
  if (profile_.asks_bigmap && is_login_name(session_.server_name())) want_file("bigmap.txt");
  for (const auto& f : profile_.login_wants) {
    // Only a file no folder has: the install's fonts folder, or one kept
    // from an earlier run.
    bool have = false;
    for (const auto& root : roots())
      for (const char* sub : {"/levels/fonts/", "/fonts/", "/levels/images/downloads/", "/"}) {
        std::error_code ec;
        have = have || std::filesystem::exists(root + sub + f, ec);
      }
    if (!have) want_file(f);
  }
}

bool Program::wanted(const std::string& name) const {
  return opt_.download_files && Draw::safe_file_name(name) && asked_.count(lower_name(name)) != 0 &&
         refused_.count(lower_name(name)) == 0;
}

void Program::save_download(const std::string& name, const std::string& data) {
  if (!wanted(name) && claims_file && Draw::safe_file_name(name) && claims_file(name)) {
    if (data.size() > opt_.max_download) {
      if (log) log(name + " is too large to keep");
    } else if (take_file) {
      take_file(name, data);
    }
    return;
  }
  // Only a file this program asked for is kept; anything else the server
  // sends is dropped.
  if (!wanted(name) || opt_.assets.empty()) return;
  if (data.size() > opt_.max_download) {
    if (log) log(name + " is too large to keep");
    refused_.insert(lower_name(name));
    return;
  }
  if (lower_name(name) == "basepackage.gupd") {
    // Kept in updatepackages/, and on a game server in its own folder too.
    std::vector<std::string> dirs{package_dir("")};
    if (!is_login_name(session_.server_name())) dirs.push_back(package_dir(session_.server_name()));
    for (const auto& d : dirs) {
      std::error_code ec;
      std::filesystem::create_directories(opt_.assets + "/" + d, ec);
      std::ofstream(opt_.assets + "/" + d + "/basepackage.gupd", std::ios::binary)
          .write(data.data(), static_cast<std::streamsize>(data.size()));
    }
    if (log) log("got basepackage.gupd (" + std::to_string(data.size()) + " bytes)");
    return;
  }
  std::string dir = opt_.assets + "/levels/images/downloads";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  std::ofstream out(dir + "/" + name, std::ios::binary);
  if (!out) {
    if (log) log("could not save " + name);
    return;
  }
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  assets_->forget(name);
  if (lower_name(name) == "pics1.png") load_tile_sheet();
  if (log) log("got " + name + " (" + std::to_string(data.size()) + " bytes)");
}

void Program::draw_hud() {
  if ((!profile_.hud_6x && !profile_.hud_4x5x) || world_.lobby) return;
  Draw::HudState s;
  if (!profile_.hud_6x) s.style = profile_.hud_4x5x == 4 ? Draw::HudState::V4 : Draw::HudState::V5;
  s.half_hearts = me_.power;
  s.gralats = me_.rupees;
  s.bombs = me_.bombs;
  s.arrows = me_.arrows;
  s.ap = me_.ap;
  s.mp = me_.mp;
  s.glove_power = me_.glove_power;
  s.sword_power = me_.sword_power;
  s.sword_image = me_.sword_image;
  s.show_stats = show_stats_;
  s.weapons_on = weapons_enabled_;
  // Beside D: selected weapon's whole image when weapons are on
  // (status-display.md; Adventure.pas WeaponsOn + Selected.Image).
  if (weapons_enabled_) {
    if (const World::Weapon* w = weapons_.selected()) {
      if (!World::hidden_weapon(w->name) && !w->image.empty()) s.weapon_image = w->image;
    }
  }
  hud_->draw(canvas_, s);
  passes_.push_back("HUD");
}

Draw::Actor Program::actor_for(int id, const World::Player& p) {
  Draw::Actor a;
  a.x = p.x;
  a.y = p.y;
  a.chat = p.chat;
  a.nick = p.nickname;
  a.ap = p.ap;
  a.gani = p.gani.empty() ? "idle" : p.gani;
  // replaceani matches the gani base name (before comma params).
  {
    std::string base = a.gani;
    if (auto c = base.find(','); c != std::string::npos) base.resize(c);
    if (auto r = replace_ani_.find(lower_name(base)); r != replace_ani_.end()) {
      if (auto c = a.gani.find(','); c != std::string::npos) a.gani = r->second + a.gani.substr(c);
      else a.gani = r->second;
    }
  }
  a.dir = p.dir;
  a.head = p.head;
  a.body = p.body;
  a.sword = p.sword_image;
  a.shield = p.shield_image;
  for (size_t i = 1; i < a.attr.size(); ++i) a.attr[i] = p.attr[i];
  for (size_t i = 0; i < a.colors.size(); ++i) a.colors[i] = p.colors[i];
  a.carry = sprite_cell(World::carried_sprite(p.carry_sprite));
  // A gani plays from the tick it was set.
  auto& start = gani_start_[id];
  if (start.first != a.gani) start = {a.gani, frame_};
  ganis_loaded_.insert(lower_name(a.gani.substr(0, a.gani.find(','))));
  a.ani_tick = frame_ - start.second;
  return a;
}

bool Program::action(std::string_view command, bool down) {
  // The 2D bindings (Graal_analysis torque/scripting.md): the arrows, A, S
  // (Space is doS2, a second sword key) and D. Q with no weapon toggles the
  // weapon state as D does (the 6.03r7 item-keys lab, world/actions.hpp);
  // with a weapon shown, D uses it and Q steps the selection (tick).
  static const struct {
    const char* name;
    unsigned move, item;
  } kBindings[] = {
      {"moveUp2D", 1u, 0}, {"moveLeft2D", 2u, 0}, {"moveDown2D", 4u, 0}, {"moveRight2D", 8u, 0},
      {"doA", 0, World::kKeyA}, {"doS", 0, World::kKeyS}, {"doS2", 0, World::kKeyS}, {"doD", 0, World::kKeyD},
      {"doQ", 0, World::kKeyD},
  };
  bool known = false;
  for (unsigned i = 0; i < sizeof kBindings / sizeof kBindings[0]; ++i) {
    if (command != kBindings[i].name) continue;
    known = true;
    action_held_ = down ? (action_held_ | (1u << i)) : (action_held_ & ~(1u << i));
    // A press counts for the next tick even when its release comes in the
    // same frame (the lab: a launcher that sends a typed letter as down
    // then up at once lost every S and D).
    if (down) action_pressed_ |= 1u << i;
  }
  action_moves_ = action_items_ = 0;
  action_d_ = action_q_ = false;
  const unsigned on = action_held_ | action_pressed_;
  for (unsigned i = 0; i < sizeof kBindings / sizeof kBindings[0]; ++i) {
    if (!(on & (1u << i))) continue;
    action_moves_ |= kBindings[i].move;
    action_items_ |= kBindings[i].item;
    if (std::string_view(kBindings[i].name) == "doD") action_d_ = true;
    if (std::string_view(kBindings[i].name) == "doQ") action_q_ = true;
  }
  return known;
}

Draw::Rect Program::sprite_cell(int sprite) const {
  int x, y, w, h;
  if (!World::sprite_rect(object_tables_, sprite, x, y, w, h)) return {0, 0, 0, 0};
  return {x, y, w, h};
}

bool Program::chat_available() {
  return !profile_.v4_scripts && !offline_ && props_sent_ && world_.have_level &&
         !world_.lobby && session_.connection().connected() && !gui_->has_content() &&
         sign_text_.empty() && !item_list_open_;
}

bool Program::chat_controls_held() const {
  if (chat_enter_held_ || chat_escape_held_ || !chat_owned_keys_.empty()) return true;
  for (auto key : {Draw::Key::Up, Draw::Key::Left, Draw::Key::Down, Draw::Key::Right,
                   Draw::Key::A, Draw::Key::S, Draw::Key::D, Draw::Key::Q, Draw::Key::Tab})
    if (window_.held(key)) return true;
  return false;
}

void Program::cancel_chat_input() {
  if (chat_active_) chat_release_pending_ = true;
  chat_active_ = false;
  chat_draft_.clear();
}

bool Program::chat_input(const Draw::InputEvent& e, bool enter_pressed) {
  if ((chat_active_ || chat_release_pending_) && e.type == Draw::InputEvent::KeyDown) {
    const int code = ScriptHost::keycode(e.key, e.ch);
    if (code) chat_owned_keys_.insert(code);
  }
  // A canceled Escape stays consumed until release, including auto-repeat.
  if (e.type == Draw::InputEvent::KeyDown && e.key == "escape" && chat_escape_held_) return true;
  if (!chat_active_ && chat_release_pending_) return true; // drain owned input through release boundary
  if (!chat_active_) {
    // Plain Enter retains its existing GUI/sign/weapon meaning. This explicit
    // project shortcut does not pretend scripts have a key-consumed result.
    if (e.type != Draw::InputEvent::KeyDown || e.key != "enter" || !enter_pressed ||
        e.mods != "ctrl" || chat_release_pending_ || !chat_available()) return false;
    chat_active_ = chat_release_pending_ = true;
    chat_draft_.clear();
    chat_owned_keys_ = keys_down_;
    chat_owned_keys_.insert(13);
    keys_down_.clear();
    return true;
  }
  if (e.type != Draw::InputEvent::KeyDown) return true; // modal keyboard/mouse ownership
  if (e.key == "escape") {
    chat_escape_held_ = true;
    cancel_chat_input();
  } else if (e.key == "enter") {
    if (enter_pressed) {
      const std::string text = chat_draft_;
      cancel_chat_input();
      if (!text.empty()) say(text);
    }
  } else if (e.mods.empty() || e.mods == "shift") {
    if (e.key == "backspace") {
      if (!chat_draft_.empty()) chat_draft_.pop_back();
    } else if (e.ch >= 32 && e.ch <= 126 && chat_draft_.size() < 223) {
      chat_draft_.push_back(static_cast<char>(e.ch));
    }
  }
  return true;
}

void Program::draw_chat_input() {
  if (!chat_active_) return;
  const int w = canvas_.width(), h = canvas_.height();
  if (w <= 0 || h <= 0) return;
  const int height = std::min(36, h), y = h - height;
  canvas_.push_clip({0, y, w, height});
  canvas_.fill_rect({0, y, w, height}, {0, 0, 32, 255});
  canvas_.frame_rect({0, y, w, height}, {255, 255, 255, 255});
  std::string tail = chat_draft_;
  while (!tail.empty() && Draw::ui_text_width("Chat: " + tail + "_", false) > std::max(0, w - 8))
    tail.erase(tail.begin());
  Draw::ui_draw_text(canvas_, 4, y + 4, "Chat: " + tail + "_", {255, 255, 255, 255}, false);
  Draw::ui_draw_text(canvas_, 4, y + 20, "ASCII 223 | Enter send | Esc cancel", {192, 192, 192, 255}, false);
  canvas_.pop_clip();
  passes_.push_back("ChatInput");
}

void Program::say(const std::string& text) {
  me_.chat = text;
  if (props_sent_) session_.connection().send(2, Net::gchar(World::kCurChat) + Net::gstring(text));
  // The player's own chat line: player.chat holds it while onPlayerChats runs.
  scripts_.player()->childOrCreate("chat")->setString(text);
  script_seen_.chat = text;
  scripts_.queue_all("PlayerChats");
}

std::string Program::window_title() const {
  // The real 6.03r7 Linux client shows the server name alone (frames lab,
  // 2026-11-13). Other rows: "Graal 5.12 - Lab Server", the rebuild's form.
  // Offline, the server name is "Offline" (the 2.x clients read
  // tiledefsOffline.txt for it: Graal_analysis client-internals/offline-tutorial-205.md).
  const std::string server = offline_ ? std::string("Offline") : session_.server_name();
  if (profile_.title_is_server) return server;
  return "Graal " + short_label(profile_.label) + " - " + server;
}

bool Program::load_offline_level(const std::string& name, bool anchor_recursive) {
  std::string data, err;
  std::vector<std::string> dirs;
  if (!offline_dir_.empty()) dirs.push_back(offline_dir_ + "/");
  for (const auto& root : roots()) dirs.insert(dirs.end(), {root + "/levels/", root + "/"});
  std::string path;
  // The start screen hands over an absolute path. A typed starting path
  // with a directory is also resolved directly, relative to the caller.
  const std::filesystem::path requested(name);
  if ((requested.is_absolute() || (anchor_recursive && requested.has_parent_path())) &&
      read_file(name, data)) path = name;
  for (const std::string& dir : dirs) {
    if (!path.empty()) break;
    if (read_file(dir + name, data)) path = dir + name;
  }
  bool found_below = false;
  if (path.empty() && !opt_.assets.empty()) {
    path = find_below(opt_.assets + "/levels", name);
    if (path.empty() || !read_file(path, data)) {
      if (log) log("offline: no level " + name);
      return false;
    }
    found_below = true;
  }
  if (path.empty()) return false;
  Files::Level lv;
  if (!Files::read_level(data, lv, err)) {
    if (log) log(name + ": " + err);
    return false;
  }
  world_.level = std::move(lv);
  world_.have_level = true;
  level_name_ = name;
  if (path == name) {  // a whole path: its folder holds the linked levels
    std::filesystem::path fp(name);
    if (offline_dir_.empty()) offline_dir_ = fp.parent_path().string();
    level_name_ = fp.filename().string();
  } else if (anchor_recursive && found_below && offline_dir_.empty()) {
    // A standalone level found by basename can also have sibling links.
    offline_dir_ = std::filesystem::path(path).parent_path().string();
  }
  me_.level = level_name_;
  player_killing_ = true;  // noplayerkilling is per level
  read_level_script();
  pick_tile_sheet();
  return true;
}

namespace {

// The arguments of each `command ` in a script, to ';', a line end or '}'.
std::vector<std::vector<std::string>> calls_of(const std::string& script, const std::string& command) {
  std::vector<std::vector<std::string>> out;
  const std::string low = lower_name(script), key = command + " ";
  for (size_t p = low.find(key); p != std::string::npos; p = low.find(key, p + key.size())) {
    if (p > 0 && (std::isalnum(static_cast<unsigned char>(low[p - 1])) || low[p - 1] == '_')) continue;
    size_t e = p + key.size();
    while (e < script.size() && script[e] != ';' && script[e] != '\n' && script[e] != '\r' && script[e] != '}') ++e;
    std::vector<std::string> args;
    std::stringstream in(script.substr(p + key.size(), e - p - key.size()));
    for (std::string a; std::getline(in, a, ',');) {
      a.erase(0, a.find_first_not_of(" \t"));
      a.erase(a.find_last_not_of(" \t") + 1);
      args.push_back(a);
    }
    out.push_back(std::move(args));
  }
  return out;
}

}  // namespace

void Program::read_level_script() {
  // Offline there is no server to run the level's NPCs, and no GS1 engine
  // here yet: like the Pascal 4.04r2 rebuild's tile defs, the lines the
  // offline tutorial's `playerenters` block sets up are read wherever they
  // stand, without their condition (rebuild reading). That block sets the
  // look (`setplayerprop` #1 sword, #2 shield, #3 head, #8 body, #Pn
  // attribute n: npc-library/gs1-command-reference-205.md), the tile sheet
  // (`addtiledef image,prefix`), the gani names (`replaceani old,new`) and
  // the first gani (`setani`).
  for (const auto& npc : world_.level.npcs) {
    for (const auto& a : calls_of(npc.script, "addtiledef")) {
      if (a.size() < 2 || a[0].empty() || a[0].find("..") != std::string::npos) continue;
      std::pair<std::string, std::string> def{lower_name(a[1]), a[0]};
      tiledefs_.erase(std::remove(tiledefs_.begin(), tiledefs_.end(), def), tiledefs_.end());
      tiledefs_.insert(tiledefs_.begin(), def);
    }
    for (const auto& a : calls_of(npc.script, "replaceani"))
      if (a.size() >= 2 && !a[0].empty()) replace_ani_[lower_name(a[0])] = a[1];
    for (const auto& a : calls_of(npc.script, "setplayerprop")) {
      if (a.size() < 2 || a[0].size() < 2 || a[0][0] != '#') continue;
      const std::string code = a[0].substr(1);
      if (code == "1") me_.sword_image = a[1];
      else if (code == "2") me_.shield_image = a[1];
      else if (code == "3") me_.head = a[1];
      else if (code == "8") me_.body = a[1];
      else if ((code[0] == 'P' || code[0] == 'p') && code.size() > 1) {
        const int n = std::atoi(code.c_str() + 1);
        if (n >= 1 && static_cast<size_t>(n) < me_.attr.size()) me_.attr[static_cast<size_t>(n)] = a[1];
      }
    }
    for (const auto& a : calls_of(npc.script, "setani"))
      if (!a.empty() && !a[0].empty()) me_.gani = a[0];
  }
}

void Program::pick_tile_sheet() {
  // An addtiledef image for every level whose name starts with its prefix.
  std::string image;
  const std::string name = lower_name(level_name_);
  for (const auto& [prefix, img] : tiledefs_)
    if (name.compare(0, prefix.size(), prefix) == 0) {
      image = img;
      break;
    }
  auto it = sheets_.find(image);
  if (it == sheets_.end() && Draw::safe_file_name(image) && !opt_.assets.empty()) {
    std::vector<std::uint8_t> bytes;
    std::string err;
    Draw::Image sheet;
    std::vector<std::string> dirs;
    if (!offline_dir_.empty()) dirs.push_back(offline_dir_);
    for (const char* sub : {"/levels/tiles", "/levels", "", "/levels/images", "/images"}) dirs.push_back(opt_.assets + sub);
    for (const auto& d : dirs)
      if (Torque::Gui::read_file(d + "/" + image, bytes, err) && Torque::Gui::decode_png(bytes, sheet, err)) {
        it = sheets_.emplace(image, std::move(sheet)).first;
        break;
      }
    if (it == sheets_.end() && log) log("offline: no tile sheet " + image);
  }
  if (it == sheets_.end()) it = sheets_.find("");
  if (it != sheets_.end()) renderer_.set_tile_sheet(it->second);
}

bool Program::start_offline(const std::string& file, double x, double y, const std::string& part) {
  cancel_chat_input();
  offline_ = true;
  have_gmap_ = false;
  offline_dir_.clear();
  tiledefs_.clear();
  replace_ani_.clear();
  world_.lobby = false;
  others_.clear();
  me_.x = x;
  me_.y = y;
  window_.set_title(window_title());
  const bool is_gmap = lower_name(file).size() > 5 && lower_name(file).compare(file.size() - 5, 5, ".gmap") == 0;
  walker_.clamp = true;
  if (!is_gmap) return load_offline_level(file, true);
  std::string data, path, err;
  if (std::filesystem::path(file).is_absolute() && read_file(file, data)) path = file;
  if (path.empty() && !opt_.assets.empty()) {
    for (const std::string& dir : {opt_.assets + "/levels/", opt_.assets + "/"})
      if (read_file(dir + file, data)) {
        path = dir + file;
        break;
      }
    if (path.empty()) {
      path = find_below(opt_.assets + "/levels", file);
      if (!path.empty() && !read_file(path, data)) path.clear();
    }
  }
  if (path.empty()) {
    if (log) log("offline: no map " + file);
    return false;
  }
  if (!Files::read_gmap(data, gmap_, err)) {
    if (log) log(file + ": " + err);
    return false;
  }
  have_gmap_ = true;
  walker_.clamp = false;  // the gmap's parts hold the edges
  offline_dir_ = std::filesystem::path(path).parent_path().string();
  // The 2.x Training starts in the centre cell (b-2 of 3 x 3).
  std::string first = part.empty() ? gmap_.at(gmap_.width / 2, gmap_.height / 2) : part;
  if (part.empty() && first.empty()) {
    // A sparse map can leave the centre vacant. Start at its first named part.
    const auto available = std::find_if(gmap_.names.begin(), gmap_.names.end(),
                                        [](const std::string& name) { return !name.empty(); });
    if (available != gmap_.names.end()) first = *available;
  }
  return !first.empty() && load_offline_level(first);
}

void Program::load_gani(std::string_view body) {
  // GSTRING name (case-insensitive; "kick.gani" is another gani), then a
  // list of header lines, comma separated, each quoted or not. The
  // newest value wins; unknown keywords are ignored; a NUL ends a line.
  Net::Reader r(body);
  std::string name = lower_name(r.gstring());
  if (!r.ok() || name.empty()) return;
  std::string rest = r.rest();
  if (!ganis_loaded_.count(name)) {
    // Not loaded yet: the client loads it now and the file's own header
    // replaces this list, so the list is lost (lab, both rounds).
    ganis_loaded_.insert(name);
    return;
  }
  const Files::Gani* cur = assets_->gani(name);
  if (!cur) return;
  Files::Gani g = *cur;
  std::vector<std::string> lines;
  std::string item;
  bool quoted = false;
  for (char c : rest) {
    if (c == '"') quoted = !quoted;
    else if (c == ',' && !quoted) lines.push_back(std::move(item)), item.clear();
    else item.push_back(c);
  }
  lines.push_back(std::move(item));
  bool changed = false;
  for (std::string line : lines) {
    if (auto z = line.find('\0'); z != std::string::npos) line.resize(z);
    const auto sp = line.find(' ');
    const std::string key = lower_name(line.substr(0, sp));
    const std::string value = sp == std::string::npos ? std::string() : line.substr(sp + 1);
    if (key == "setbackto") g.set_back_to = value, changed = true;
    else if (key == "loop") g.loop = true, changed = true;
    else if (key == "continuous") g.continuous = true, changed = true;
    else if (key == "singledirection") g.single_direction = true, changed = true;
    // DEFAULT* lines had no visible effect in the lab; others are ignored.
  }
  if (changed) assets_->put_gani(name, std::move(g));
}

void Program::gani_fall_back(World::Player& p) {
  // Only while nothing of the client's own drives the gani (the item keys,
  // hurt and death set theirs back themselves).
  if (item_keys_.busy() || health_.hurting() || health_.dead() || p.gani.empty()) return;
  const std::string base = p.gani.substr(0, p.gani.find(','));
  const Files::Gani* g = assets_->gani(base);
  if (!g || g->loop || g->set_back_to.empty()) return;
  auto it = gani_start_.find(-1);
  if (it == gani_start_.end() || it->second.first != p.gani) return;
  if (frame_ - it->second.second < g->total_ticks()) return;
  p.gani = g->set_back_to;
}

// Links are tested on the player's own walk, at one point: the body's
// centre (x + 1.5, y + 2) pushed 1.25 tiles ahead along the walk (the
// 2.05 lab measured 1 to 1.5 ahead; Graal_analysis
// protocol/link-test-2026-11-04.md). Online the client asks with
// LEVELWARP (0: x*2, y*2, level) and waits for the server's answer;
// offline it loads the level itself. "playerx"/"playery" (or a negative
// number) keep the player's coordinate.
void Program::follow_link(double dx, double dy) {
  if (world_.lobby || !world_.have_level || (!offline_ && (!props_sent_ || link_warp_pending_))) return;
  constexpr double kAhead = 1.25;
  const double px = me_.x + 1.5 + (dx > 0 ? kAhead : dx < 0 ? -kAhead : 0.0);
  const double py = me_.y + 2.0 + (dy > 0 ? kAhead : dy < 0 ? -kAhead : 0.0);
  const Files::Link* hit = nullptr;
  for (const auto& l : world_.level.links)
    if (px >= l.x && px < l.x + l.w && py >= l.y && py < l.y + l.h) {
      hit = &l;
      break;
    }
  if (!hit || hit->dest.empty()) return;
  auto arrival = [](const std::string& v, double keep) {
    if (v.empty() || lower_name(v).compare(0, 6, "player") == 0) return keep;
    char* end = nullptr;
    const double n = std::strtod(v.c_str(), &end);
    return end != v.c_str() && n >= 0 ? n : keep;
  };
  const double nx = arrival(hit->newx, me_.x), ny = arrival(hit->newy, me_.y);
  const std::string dest = hit->dest;
  if (offline_) {
    if (!load_offline_level(dest)) return;
    me_.x = nx;
    me_.y = ny;
    return;
  }
  auto half = [](double v) { return static_cast<int>(std::lround(std::max(0.0, std::min(v * 2, 223.0)))); };
  session_.connection().send(0, Net::gchar(half(nx)) + Net::gchar(half(ny)) + dest);
  link_warp_pending_ = true;
  link_dest_ = dest;
  link_x_ = nx;
  link_y_ = ny;
  ++link_warps_sent_;
}

void Program::clear_own_chat() {
  if (profile_.v4_scripts || offline_) return;
  if (me_.chat != own_chat_seen_) {
    own_chat_seen_ = me_.chat;
    own_chat_since_ = frame_;
    return;
  }
  if (me_.chat.empty() || frame_ - own_chat_since_ < 60) return;  // 60 ticks of 50 ms
  me_.chat.clear();
  own_chat_seen_.clear();
  if (props_sent_) session_.connection().send(2, Net::gchar(World::kCurChat) + Net::gstring(""));
}

void Program::send_enter_level() {
  if (!enter_level_pending_ || offline_) return;
  enter_level_pending_ = false;
  if (profile_.sends_enter_level) session_.connection().send(46, Net::gchar(1));
}

void Program::cross_gmap_edge() {
  int gx = 0, gy = 0;
  if (!have_gmap_ || !gmap_.find(level_name_, gx, gy)) return;
  // The gmap is one board in global tiles (local + 64 * cell): a step to
  // x 64 is x 0 of the next part, a step below 0 is x 63.5 of the one
  // before (the 2.22 lab crossing, Graal_analysis
  // client-internals/feature-specs/06-gmap-overworld.md). With no part
  // beyond, the board's edge holds, as on a single level.
  const double side = Files::kBoardSide, edge = side - 2.0;
  auto wrap = [&](double& v, int& cell, bool horizontal) {
    int d = v < 0 ? -1 : v >= side ? 1 : 0;
    const std::string next = d ? (horizontal ? gmap_.at(gx + d, gy) : gmap_.at(gx, gy + d)) : std::string();
    if (d && !next.empty() && load_offline_level(next)) {
      v -= d * side;
      cell += d;
      return;
    }
    const bool open_after = !(horizontal ? gmap_.at(gx + 1, gy) : gmap_.at(gx, gy + 1)).empty();
    v = std::max(0.0, std::min(v, open_after ? side - 0.5 : edge));
  };
  wrap(me_.x, gx, true);
  wrap(me_.y, gy, false);
}

void Program::list_player(int id, const World::Player& p, int flags) {
  ListRow row;
  row.id = id;
  row.nick = (flags & kListSelf) ? std::string() : p.nickname;  // the lab's 5.12 sent its own row with no nick
  row.head = p.head;
  std::string account = p.account, level = p.level;
  if (flags & kListSelf) {  // what the client knows of itself when the server has not said
    if (account.empty()) account = opt_.account;
    if (level.empty()) level = level_name_;
  }
  row.props = "account=" + account + ",level=" + level + ",communityname=" + p.community + ",attr[1]=" + p.attr[1];
  row.flags = flags;
  auto it = listed_.find(id);
  if (it != listed_.end() && it->second == row) return;
  listed_[id] = row;
  if (list_update) list_update(row);
}

void Program::unlist(int id) {
  listed_.erase(id);
  if (list_delete) list_delete(id);
}

void Program::unlist_all() {
  // Others first, then the client's own row, which the lab's 5.12 deleted
  // on every disconnect.
  std::vector<int> ids;
  for (const auto& [id, row] : listed_)
    if (!(row.flags & kListSelf)) ids.push_back(id);
  for (int id : ids) unlist(id);
  listed_.erase(self_list_id_);
  if (list_delete) list_delete(self_list_id_);
  everyone_.clear();
  found_players_.clear();
}

bool Program::start() {
  // The lab's 5.12 deleted its own row before the first connect.
  if (list_delete) list_delete(self_list_id_);
  session_.set_secure(opt_.secure, opt_.server_key);
  bool ok = session_.start(opt_.host, opt_.port, opt_.account, opt_.password, opt_.language, opt_.server_name);
  window_.set_title(window_title());
  return ok;
}

void Program::load_local_level(const std::string& name) {
  if (opt_.assets.empty() || !Draw::safe_file_name(name)) return;
  std::string data, err;
  for (const std::string& dir : {opt_.assets + "/levels/", opt_.assets + "/"}) {
    if (!read_file(dir + name, data)) continue;
    Files::Level lv;
    if (Files::read_level(data, lv, err)) {
      world_.level = std::move(lv);
      world_.have_level = true;
    } else if (log) {
      log(name + ": " + err);
    }
    return;
  }
}

void Program::on_message(int id, std::string_view body) {
  // The script cache is per server host (weblevels/<host>).
  if (!opt_.assets.empty() && cache_server_ != session_.server_host()) {
    cache_server_ = session_.server_host();
    scripts_.set_cache_dir(opt_.assets + "/weblevels/" + cache_server_);
  }
  if (profile_.v4_scripts && on_npc_message(id, body)) return;
  // The weapon list; the scripts also see 33, 34 and 194.
  switch (id) {
    case 33: {  // PLO_NPCWEAPONADD: str name, then the NPC props (0: image)
      Net::Reader wr(body);
      std::string name = wr.gstring(), image;
      if (!wr.ok() || name.empty()) {
        name = std::string(body);
      } else if (wr.gchar() == 0 && wr.ok()) {
        image = wr.gstring();
        if (!wr.ok()) image.clear();
      }
      weapons_.add(name, image);
      break;
    }
    case 34:  // PLO_NPCWEAPONDEL: the name
      weapons_.remove(std::string(body));
      break;
    case 43: {  // PLO_DEFAULTWEAPON: the item index
      Net::Reader wr(body);
      int item = static_cast<int>(wr.gchar());
      if (wr.ok()) weapons_.add_default(item);
      return;
    }
    case 40:  // PLO_HURTPLAYER: s attacker, c dx, c dy, c power
      if (player_killing_) send_packets(health_.on_hurt_player(me_, body, others_));
      return;
    case 194:  // PLO_RESETCLIENT: the weapon list follows
      weapons_.clear();
      scripts_.clear_weapons();
      return;
    default:
      break;
  }
  if (combat_.on_message(id, body)) return;
  if (scripts_.on_message(id, body)) return;
  Net::Reader r(body);
  switch (id) {
    case 22: {  // PLO_ITEMADD: c x*2, c y*2, c item
      if (body.size() < 3) break;
      double fx = r.gchar() / 2.0, fy = r.gchar() / 2.0;
      int item = static_cast<int>(r.gchar());
      if (r.ok() && World::is_floor_item(item)) floor_items_.add(fx, fy, item);
      break;
    }
    case 23: {  // PLO_ITEMDEL: c x*2, c y*2
      if (body.size() < 2) break;
      double fx = r.gchar() / 2.0, fy = r.gchar() / 2.0;
      if (r.ok()) floor_items_.remove_at(fx, fy);
      break;
    }
    case 6:  // PLO_LEVELNAME
      // The same name again after its board (a Seihai gserver sends it
      // once more with the level's props) keeps the board.
      // So does a repeat before the board (gs2emu can send 6 twice for
      // one link): one entry, one 46.
      if (!level_name_.empty() && body == level_name_) break;
      cancel_chat_input();
      level_name_ = std::string(body);
      if (link_warp_pending_ && lower_name(level_name_) == lower_name(link_dest_)) {
        // The server answers a LEVELWARP with the level alone (no 14,
        // lab 2026-11-20): the client puts itself at the link's arrival.
        me_.x = link_x_;
        me_.y = link_y_;
        mover_.reset(me_);
      }
      link_warp_pending_ = false;
      world_.level = Files::Level{};
      world_.have_level = false;
      item_keys_.new_level();
      effects_.clear();
      floor_items_.clear();
      combat_.clear();
      player_killing_ = true;  // noplayerkilling is per level
      entry_x_ = me_.x;  // where a dead player comes back
      entry_y_ = me_.y;
      if (profile_.v4_scripts) clear_level_npcs();
      load_local_level(level_name_);
      scripts_.queue_all("PlayerEnters");
      // 46 goes before the new level's first props: now when the client
      // is already sending props, else just before its initial props.
      enter_level_pending_ = true;
      if (props_sent_) send_enter_level();
      break;
    case 7: {  // PLO_BOARDMODIFY: x, y, w, h, then the tiles row by row
      int x = static_cast<int>(r.gchar()), y = static_cast<int>(r.gchar());
      int w = static_cast<int>(r.gchar()), h = static_cast<int>(r.gchar());
      if (world_.level.layers.empty() || !r.ok()) break;
      for (int ty = y; ty < y + h; ++ty)
        for (int tx = x; tx < x + w; ++tx) {
          unsigned t = r.gshort();
          if (!r.ok()) break;
          if (tx >= 0 && ty >= 0 && tx < Files::kBoardSide && ty < Files::kBoardSide)
            world_.level.layers[0][static_cast<size_t>(tx + ty * Files::kBoardSide)] = static_cast<uint16_t>(t);
        }
      break;
    }
    case 101: {  // PLO_BOARDPACKET
      std::string err;
      if (Files::apply_board_packet(body, world_.level, err))
        world_.have_level = true;
      else if (log)
        log(err);
      break;
    }
    case 1: {  // PLO_LEVELLINK: "dest x y w h newx newy"
      std::istringstream in{std::string(body)};
      std::vector<std::string> tok;
      for (std::string t; in >> t;) tok.push_back(t);
      if (tok.size() >= 7) {
        Files::Link k;
        size_t n = tok.size();
        for (size_t i = 0; i + 6 < n; ++i) k.dest += (i ? " " : "") + tok[i];
        k.x = std::atoi(tok[n - 6].c_str());
        k.y = std::atoi(tok[n - 5].c_str());
        k.w = std::atoi(tok[n - 4].c_str());
        k.h = std::atoi(tok[n - 3].c_str());
        k.newx = tok[n - 2];
        k.newy = tok[n - 1];
        world_.level.links.push_back(k);
      }
      break;
    }
    case 4: {  // PLO_LEVELCHEST: x, y, item, sign
      Files::Chest c;
      c.x = static_cast<int>(r.gchar());
      c.y = static_cast<int>(r.gchar());
      c.item = static_cast<int>(r.gchar());
      c.sign = static_cast<int>(r.gchar());
      if (r.ok()) world_.level.chests.push_back(c);
      break;
    }
    case 9: {  // PLO_PLAYERPROPS
      World::apply_own_props(r, me_, profile_.own_props, profile_.last_prop);
      if (!props_sent_) {
        // Logged in: the client's own props, then only what moves.
        send_enter_level();
        session_.connection().send(2, World::initial_props(me_, profile_.platform));
        mover_.reset(me_);
        props_sent_ = true;
        if (logged_in) logged_in();
      }
      if (me_.id > 0 && me_.id != self_list_id_) {
        listed_.erase(self_list_id_);
        self_list_id_ = me_.id;
      }
      list_player(self_list_id_, me_, kListSelf);
      break;
    }
    case 8: {  // PLO_OTHERPLPROPS: GSHORT id, then props
      if (body.size() < 2) break;
      int pid = static_cast<int>(r.gshort());
      World::Player& o = others_[pid];
      o.id = pid;
      World::apply_props(r, o, true, profile_.last_prop);
      if (o.gone) {
        others_.erase(pid);
        gani_start_.erase(pid);
      }
      // The player list keeps everyone the server names, on any level,
      // until the player leaves the server.
      Net::Reader all(body.substr(2));
      World::Player& e = everyone_[pid];
      e.id = pid;
      World::apply_props(all, e, true, profile_.last_prop);
      if (e.disconnected) {
        everyone_.erase(pid);
        if (listed_.count(pid)) unlist(pid);
      } else {
        list_player(pid, e, kListServer);
      }
      break;
    }
    case 15:  // PLO_WARPFAILED: the level asked for is not there
      link_warp_pending_ = false;
      break;
    case 14:    // PLO_PLAYERWARP: c x*2, c y*2, level
    case 49: {  // PLO_PLAYERWARP2: c x*2, c y*2, c z, c gmap x, c gmap y, level
      me_.x = r.gchar() / 2.0;
      me_.y = r.gchar() / 2.0;
      if (id == 49) {
        r.gchar();
        me_.gmap_x = static_cast<int>(r.gchar());
        me_.gmap_y = static_cast<int>(r.gchar());
      }
      me_.level = r.rest();
      link_warp_pending_ = false;
      others_.clear();
      mover_.reset(me_);
      break;
    }
    case 102: {  // PLO_FILE: GINT5 mod time, GCHAR name length, name, data
      r.gint5();
      size_t n = r.gchar();
      std::string rest = r.rest();
      if (!r.ok() || rest.size() < n) break;
      std::string name = rest.substr(0, n), data = rest.substr(n);
      if (auto it = large_.find(name); it != large_.end()) {
        if (it->second.size() + data.size() > opt_.max_download) {
          // Later chunks of this file are dropped too: the name is refused,
          // so they are not saved as if each were a whole file.
          if (log) log(name + " is too large to keep");
          refused_.insert(lower_name(name));
          large_.erase(it);
        } else {
          it->second += data;
        }
      } else {
        save_download(name, data);
      }
      break;
    }
    case 68:  // PLO_LARGEFILESTART: name; 102 chunks follow until 69
      if (wanted(std::string(body)) || (claims_file && Draw::safe_file_name(std::string(body)) && claims_file(std::string(body))))
        large_[std::string(body)].clear();
      break;
    case 69:  // PLO_LARGEFILEEND: name
      if (auto it = large_.find(std::string(body)); it != large_.end()) {
        std::string data = std::move(it->second);
        large_.erase(it);
        save_download(std::string(body), data);
      }
      break;
    case 30:  // PLO_FILESENDFAILED: name (it stays asked, so it is not asked again)
      if (log) log("the server has no " + std::string(body));
      break;
    case 195:  // PLO_LOADGANI: name, then header lines
      load_gani(body);
      break;
    case 111:  // creationtime.dat: the whole body, byte for byte (6.03r7)
      creation_time_ = std::string(body);
      if (!opt_.assets.empty()) {
        std::ofstream f(std::filesystem::path(opt_.assets) / "creationtime.dat", std::ios::binary | std::ios::trunc);
        f.write(creation_time_.data(), static_cast<std::streamsize>(creation_time_.size()));
        if (!f && log) log("could not write creationtime.dat");
      }
      break;
    case 198: {  // GINT5, stored on the connection
      const uint64_t v = r.gint5();
      if (r.ok()) value_198_ = v;
      break;
    }
    case 109: {  // GINT5 time, GCHAR-length file name, GCHAR-length URL
      FileRedirect fr;
      fr.time = r.gint5();
      std::string name = r.gstring();
      fr.url = r.gstring();
      if (r.ok() && !name.empty()) file_redirects_[name] = fr;
      break;
    }
    case 178:  // the session follows the warp; the title follows the name
      props_sent_ = false;
      enter_level_pending_ = false;
      others_.clear();
      unlist_all();  // the next server names its own players
      break;
    default:
      break;
  }
}

bool Program::tick() {
  const int old_power = me_.power;
  const bool had_player = offline_ || props_sent_;
  if (!offline_) session_.tick();
  if (!offline_ && session_.logins() != logins_seen_) {
    logins_seen_ = session_.logins();
    if (logins_seen_ > 0 && profile_.update_packages && opt_.download_files) ask_update_packages();
  }
  world_.lobby = !offline_ && session_.lobby_mode();
  if (window_.title() != window_title()) window_.set_title(window_title());

  chat_blocks_tick_ = chat_active_ || chat_release_pending_;
  if (chat_active_ && !chat_available()) cancel_chat_input();
  bool escape_closed_item_list = false;
  for (Draw::Key k = window_.poll_key(); k != Draw::Key::NoKey; k = window_.poll_key()) {
    if (k == Draw::Key::Escape && (chat_active_ || chat_release_pending_ || chat_escape_held_)) {
      chat_escape_held_ = true;
      cancel_chat_input();
      chat_blocks_tick_ = true;
      continue;
    }
    if (k == Draw::Key::Escape && item_list_open_) {
      item_list_open_ = false;  // Esc closes the item list
      escape_closed_item_list = true;
      continue;
    }
    if (k == Draw::Key::Close || (k == Draw::Key::Escape && !gui_->has_content() && !(profile_.escape_menu && !weapons_.any_shown()))) quit_ = true;
  }
  // Input the GUI does not take goes to the weapon scripts (onKeyPressed,
  // onMouseDown, keydown2) and the say2 box.
  for (Draw::InputEvent e; window_.poll_input(e);) {
    const bool enter_pressed = e.type == Draw::InputEvent::KeyDown && e.key == "enter" && !chat_enter_held_;
    if (e.key == "enter" && e.type != Draw::InputEvent::MouseDown)
      chat_enter_held_ = e.type == Draw::InputEvent::KeyDown;
    if (e.key == "escape" && e.type == Draw::InputEvent::KeyUp) chat_escape_held_ = false;
    // Releases update physical state even when an overlay takes the event.
    if (e.type == Draw::InputEvent::KeyUp) {
      const int code = ScriptHost::keycode(e.key, e.ch);
      keys_down_.erase(code);
      chat_owned_keys_.erase(code);
    }
    if (escape_closed_item_list && e.type == Draw::InputEvent::KeyDown &&
        ScriptHost::keycode(e.key, e.ch) == 27) {
      keys_down_.insert(27);
      continue; // the same press also arrives in the window input queue
    }
    if (gui_->has_content() && gui_->input(e)) continue;
    if (item_list_open_) {
      item_list_input(e);
      continue;
    }
    if (chat_input(e, enter_pressed)) {
      chat_blocks_tick_ = true;
      continue;
    }
    if (profile_.escape_menu && !gui_->has_content() && !weapons_.any_shown() &&
        e.type == Draw::InputEvent::KeyDown && ScriptHost::keycode(e.key, e.ch) == 27) {
      if (keys_down_.insert(27).second) {
        me_.status ^= 1;
        send_packets({{2, Net::gchar(World::kStatus) + Net::gchar(me_.status)}});
      }
      continue;
    }
    if (!world_.lobby) script_input(e);
  }
  chat_blocks_tick_ |= chat_active_ || chat_release_pending_;
  if (!chat_active_ && !chat_controls_held()) chat_release_pending_ = false;
  script_tick();
  if (world_.lobby && action_pressed_) {  // no stale press when the game starts
    action_pressed_ = 0;
    action("", false);
  }
  // Walking: half a tile per held arrow per tick, against the walls.
  if (!world_.lobby) {
    auto& p = me_;
    unsigned keys = (window_.held(Draw::Key::Up) ? 1u : 0u) | (window_.held(Draw::Key::Left) ? 2u : 0u) |
                    (window_.held(Draw::Key::Down) ? 4u : 0u) | (window_.held(Draw::Key::Right) ? 8u : 0u) |
                    action_moves_;
    // D, Q and Tab toggle the same status bit while no weapon is shown
    // (item-keys lab). With one, D uses the selected weapon and Q or Tab
    // opens and closes the item list.
    const bool d_held = !chat_blocks_tick_ && (window_.held(Draw::Key::D) || action_d_);
    const bool q_held = !chat_blocks_tick_ && (window_.held(Draw::Key::Q) || window_.held(Draw::Key::Tab) || action_q_);
    const bool armed = weapons_.any_shown();
    unsigned items = (window_.held(Draw::Key::A) ? World::kKeyA : 0u) |
                     (window_.held(Draw::Key::S) ? World::kKeyS : 0u) |
                     (!armed && (d_held || q_held) ? World::kKeyD : 0u) |
                     (action_items_ & (World::kKeyA | World::kKeyS));
    // Script movement/freeze gates hold walking and built-in item keys.
    if (chat_blocks_tick_ || freeze_left_ > 0 || !def_movement_) {
      keys = 0;
      items = 0;
    }
    const bool q_pressed = armed && q_held && !weapon_keys_[1];
    const bool d_pressed = armed && d_held && !weapon_keys_[0] && weapons_enabled_ && freeze_left_ <= 0;
    weapon_keys_[0] = armed && d_held;
    weapon_keys_[1] = armed && q_held;
    // A press latched by action() has now been seen once.
    if (action_pressed_) {
      action_pressed_ = 0;
      action("", false);
    }
    if (!armed) item_list_open_ = false;
    if (item_list_open_) {
      // The list holds the game: the item key closes it, so do A, S, D.
      if (q_pressed || d_pressed || (items & (World::kKeyA | World::kKeyS))) item_list_open_ = false;
      keys = 0;
      items = 0;
    } else if (q_pressed && select_weapons_enabled_) {
      item_list_open_ = true;
      keys = 0;
      items = 0;
    }
    // Dead: nothing but an arrow key, which brings the player back where
    // the level was entered. Hurt: the knockback holds the walk.
    if (health_.dead()) {
      if (keys) send_packets(health_.respawn(p, entry_x_, entry_y_, level_name_));
      keys = 0;
      items = 0;
    } else if (health_.hurting()) {
      keys = 0;
      items &= ~World::kKeyD;
    }
    if (d_pressed && !item_list_open_ && !health_.dead() && !item_keys_.busy() && !item_keys_.carrying()) fire_weapon();
    // The item keys first (sword, lift, throw, grab); a swing or a lift
    // holds the walk.
    int carried = p.carry_sprite;
    auto sent = item_keys_.tick(p, items, keys, world_.level, object_tables_, tile_types_);
    for (const auto& pk : sent) {
      // What the keys did, for the effects: a throw, or a bush cut.
      if (pk.id == 11)
        effects_.throw_object(carried, static_cast<int>(std::lround(p.x * Draw::kTile)),
                              static_cast<int>(std::lround(p.y * Draw::kTile)), p.dir);
      if (pk.id == 1 && p.gani == "sword" && pk.body.size() >= 2) {
        Net::Reader br(pk.body);
        int bx = static_cast<int>(br.gchar()), by = static_cast<int>(br.gchar());
        effects_.cut_bush(bx, by);
      }
      // Local lay: show the floor item at once (Adventure.AddItem before send).
      if (pk.id == 12 && pk.body.size() >= 3) {
        Net::Reader ir(pk.body);
        double ix = ir.gchar() / 2.0, iy = ir.gchar() / 2.0;
        int item = static_cast<int>(ir.gchar());
        if (ir.ok()) floor_items_.add(ix, iy, item);
      }
    }
    if (props_sent_) {
      for (const auto& pk : sent) session_.connection().send(pk.id, pk.body);
      if (!sent.empty()) mover_.gani_sent(p);
    }
    const double walk_x = p.x, walk_y = p.y;
    std::string action =
        walker_.tick(p, item_keys_.busy() ? 0u : keys, world_.level, tile_types_, item_keys_.carrying());
    if (offline_) cross_gmap_edge();
    if (p.x != walk_x || p.y != walk_y) follow_link(p.x - walk_x, p.y - walk_y);
    for (const auto& pk : item_keys_.touch_chests(p, item_keys_.busy() ? 0u : keys, world_.level)) {
      Net::Reader cr(pk.body);
      int cx = static_cast<int>(cr.gchar()), cy = static_cast<int>(cr.gchar());
      for (const auto& ch : world_.level.chests)
        if (ch.x == cx && ch.y == cy) effects_.chest_item(ch.item, cx, cy);
      if (props_sent_) session_.connection().send(pk.id, pk.body);
    }
    if (!action.empty() && props_sent_) session_.connection().send(38, action);
    gani_fall_back(p);
    clear_own_chat();
    // While a link warp is out the walk is not sent: the server would
    // take the old x for the new level (a blip at the far edge, lab
    // 2026-11-20). The arrival is the next position it hears.
    if (props_sent_ && !link_warp_pending_) {
      std::string moved = mover_.diff(p);
      if (!moved.empty()) session_.connection().send(2, moved);
    }
  }
  // The thrown objects, pieces, leaves and chest items; a chest item's
  // time out sends its ITEMDEL.
  for (const auto& pk : effects_.tick())
    if (props_sent_) session_.connection().send(pk.id, pk.body);
  // Floor items (bush gralats, lays): life, pickup, expire.
  for (const auto& pk : floor_items_.tick(me_, props_sent_ && !offline_))
    if (props_sent_) session_.connection().send(pk.id, pk.body);
  // Bombs burn, blasts age, shots fly; an own bomb's explosion and the
  // board it changed go out.
  if (!world_.lobby) {
    send_packets(combat_.tick(world_.level, object_tables_, tile_types_));
    // What hurts this player: blasts, other players' shots and swings.
    // noplayerkilling drops the PvP ones (other players' blasts, shots, swings).
    std::vector<World::Packet> back;
    for (const auto& h : combat_.hits_on(me_, object_tables_, back)) {
      if (!player_killing_ && h.pvp) continue;
      send_packets(health_.hit(me_, h.hearts, h.kx, h.ky));
    }
    send_packets(back);
    if (player_killing_) send_packets(health_.check_swords(me_, others_));
    health_.tick(me_, world_.level, tile_types_);
  }
  send_counts();
  if (opt_.download_files && props_sent_ && frame_ % 10 == 0) ask_for_missing();
  ++frame_;
  world_.player = actor_for(-1, me_);
  // Our own load shows from the press on, before its carry sprite is sent.
  // Lay mode shows the offered floor/equip item over the head the same way.
  if (item_keys_.carrying()) {
    world_.player.carry = sprite_cell(World::carried_sprite(item_keys_.carry_sprite()));
    world_.player.lift_tick = item_keys_.lifting() ? world_.player.ani_tick : -1;
  } else if (item_keys_.laying()) {
    world_.player.carry = sprite_cell(World::item_sprite(item_keys_.laying_item()));
    world_.player.lift_tick = -1;
  }
  world_.effects.clear();
  for (const auto& pc : effects_.pieces()) {
    Draw::Rect r = sprite_cell(pc.sprite);
    if (r.width > 0) world_.effects.push_back({r, pc.x, pc.y, {}});
  }
  auto floor_size = [](int sprite, int& w, int& h, void* ctx) -> bool {
    auto* self = static_cast<Program*>(ctx);
    Draw::Rect r = self->sprite_cell(sprite);
    if (r.width <= 0) return false;
    w = r.width;
    h = r.height;
    return true;
  };
  for (const auto& pc : floor_items_.pieces(floor_size, this)) {
    Draw::Rect r = sprite_cell(pc.sprite);
    if (r.width > 0) world_.effects.push_back({r, pc.x, pc.y, {}});
  }
  combat_effects();
  world_.others.clear();
  for (const auto& [pid, o] : others_) {
    if (!o.level.empty() && !me_.level.empty() && o.level != me_.level) continue;
    world_.others.push_back(actor_for(pid, o));
  }

  // One notification point for server props and victim-side health changes.
  // Initial login props are not a hit; an unchanged server echo is not another hit.
  if (had_player && (offline_ || props_sent_)) player_changed(old_power);
  sync_player_in();
  if (profile_.v4_scripts) npc_touches();
  scripts_.tick();
  sync_player_out();
  if (profile_.v4_scripts) {
    npcs_from_scripts();
    npcs_to_world();
  }
  gui_->pick_content();
  if (chat_active_ && !chat_available()) cancel_chat_input();
  gui_->screen().advance(0.05);  // the show-images' emitters, one 50 ms tick
  passes_.clear();
  if (gui_->has_content()) {
    // RenderGUI: the content and dialogs; the world shows in the playfield.
    canvas_.clear({0, 0, 0, 255});
    gs2::gui::drawScreen(gui_->screen(), *painter_);
    painter_->reset_clip();
    passes_.push_back("RenderGUI");
  } else {
    renderer_.draw(canvas_, world_, Draw::follow(world_, canvas_.width(), canvas_.height()),
                   [this](const std::string& name) { passes_.push_back(name); });
    draw_show_images(false);
    // Day/night below the HUD (drawaslight sits above this tint).
    canvas_.multiply_tint({0, 0, canvas_.width(), canvas_.height()}, screen_effect_[0], screen_effect_[1],
                          screen_effect_[2], screen_effect_[3]);
    draw_hud();
    draw_item_list();
    draw_show_images(true);
    draw_sign();
    draw_chat_input();
  }
  if (screen_overlay_on_) {
    Draw::Canvas layer(canvas_.width(), canvas_.height(), {0, 0, 0, 0});
    std::swap(canvas_, layer);
    draw_show_images(true, true);
    std::swap(canvas_, layer);
    screen_overlay_ = layer.surface();
  } else if (!screen_overlay_.empty()) {
    screen_overlay_ = Torque::Gui::Image();
  }
  window_.present(canvas_.surface());
  return !quit_;
}

// ------------------------------------------------------------- weapons

void Program::send_packets(const std::vector<World::Packet>& out) {
  if (!props_sent_) return;
  for (const auto& pk : out) session_.connection().send(pk.id, pk.body);
}

void Program::send_counts() {
  // Rebuild reading: the client tells the server its new counts after a
  // bomb or an arrow (props 4 and 5), as the server keeps them.
  if (!props_sent_) {
    sent_arrows_ = me_.arrows;
    sent_bombs_ = me_.bombs;
    return;
  }
  std::string props;
  if (me_.arrows != sent_arrows_ && sent_arrows_ >= 0)
    props += Net::gchar(World::kArrows) + Net::gchar(static_cast<unsigned>(std::clamp(me_.arrows, 0, 99)));
  if (me_.bombs != sent_bombs_ && sent_bombs_ >= 0)
    props += Net::gchar(World::kBombs) + Net::gchar(static_cast<unsigned>(std::clamp(me_.bombs, 0, 99)));
  sent_arrows_ = me_.arrows;
  sent_bombs_ = me_.bombs;
  if (!props.empty()) session_.connection().send(2, props);
}

void Program::fire_weapon() {
  const World::Weapon* w = weapons_.selected();
  if (!w || World::hidden_weapon(w->name)) return;
  // A server weapon with a GS2 script: onWeaponFired.
  if (scripts_.fire(w->name)) return;
  switch (w->item) {
    case 8: send_packets(combat_.lay_bomb(me_, 1)); break;
    case 12: send_packets(combat_.lay_bomb(me_, 2)); break;
    case 23: send_packets(combat_.lay_bomb(me_, 3)); break;
    case 7: send_packets(combat_.shoot(me_, 0)); break;
    case 20: send_packets(combat_.shoot(me_, 1)); break;
    case 21: send_packets(combat_.shoot(me_, 2)); break;
    case 22: send_packets(combat_.shoot(me_, 3)); break;
    default: break;
  }
  send_counts();
}

void Program::register_weapon_commands() {
  // The GS1 names the built-in weapons' scripts call, kept in GS2
  // (Graal_analysis npc-library/gs1-reference-205.md): putbomb power, x, y;
  // shootarrow dir; shootfireball, shootfireblast and shootnuke dir. That the
  // 6.x command run has these exact names is a reading; the run is not
  // copied out in client-internals/gs2-builtins-6113.md.
  gs2::Machine& m = scripts_.machine();
  m.addCommand("putbomb", "nnn", [this](gs2::Machine& mm, gs2::Var&, std::vector<gs2::Value>& a) {
    send_packets(combat_.put_bomb(static_cast<int>(mm.toNumber(a[0])), mm.toNumber(a[1]), mm.toNumber(a[2])));
    return gs2::Value::number(0);
  });
  // putleaps(kind, x, y): object-explosion burst (GS1; kind 0..5 bush..water).
  m.addCommand("putleaps", "nnn", [this](gs2::Machine& mm, gs2::Var&, std::vector<gs2::Value>& a) {
    effects_.put_leaps(static_cast<int>(mm.toNumber(a[0])), mm.toNumber(a[1]), mm.toNumber(a[2]));
    return gs2::Value::number(0);
  });
  static const char* kShots[4] = {"shootarrow", "shootfireball", "shootfireblast", "shootnuke"};
  for (int kind = 0; kind < 4; ++kind)
    m.addCommand(kShots[kind], "n", [this, kind](gs2::Machine& mm, gs2::Var&, std::vector<gs2::Value>& a) {
      World::Player p = me_;
      p.dir = static_cast<int>(mm.toNumber(a[0])) & 3;
      p.arrows = 1;  // a script's shot takes no arrow
      send_packets(combat_.shoot(p, kind));
      return gs2::Value::number(0);
    });
}

void Program::fill_player_object(const gs2::VarPtr& pl, const World::Player& p,
                                 const std::string& account_fallback) {
  auto num = [&](const char* k, double v) { pl->childOrCreate(k)->setNumber(v); };
  auto str = [&](const char* k, const std::string& v) { pl->childOrCreate(k)->setString(v); };
  num("x", p.x);
  num("y", p.y);
  num("z", p.z);
  num("dir", p.dir);
  num("bombs", p.bombs);
  num("darts", p.arrows);
  num("rupees", p.rupees);
  num("hearts", p.power / 2.0);
  num("fullhearts", p.max_power);
  num("mp", p.mp);
  num("ap", p.ap);
  num("id", p.id);
  num("paused", 0);
  const std::string account = p.account.empty() ? account_fallback : p.account;
  str("account", account);
  str("nick", p.nickname);
  str("communityname", p.community.empty() ? account : p.community);
  str("head", p.head);
  str("body", p.body);
  str("ani", p.gani);
  str("chat", p.chat);
  str("level", p.level);
  const std::string lv = lower_name(p.level);
  str("gmap", lv.size() > 5 && lv.compare(lv.size() - 5, 5, ".gmap") == 0 ? p.level : std::string());
  std::string guild;
  if (auto o = p.nickname.rfind('('); o != std::string::npos && !p.nickname.empty() && p.nickname.back() == ')')
    guild = p.nickname.substr(o + 1, p.nickname.size() - o - 2);
  str("guild", guild);
}

void Program::sync_player_in() {
  gs2::VarPtr pl = scripts_.player();
  fill_player_object(pl, me_, opt_.account);
  pl->childOrCreate("freezetime")->setNumber(freeze_left_ > 0 ? freeze_left_ : -1);
  // attr[0..30] and colors[0..4] as arrays.
  gs2::VarPtr attr = pl->childOrCreate("attr");
  if (attr->kind() != gs2::Var::Kind::Array || attr->elements().size() != me_.attr.size()) attr->setArray(me_.attr.size());
  for (size_t i = 0; i < me_.attr.size(); ++i) attr->elements()[i]->setString(me_.attr[i]);
  gs2::VarPtr colors = pl->childOrCreate("colors");
  if (colors->kind() != gs2::Var::Kind::Array || colors->elements().size() != me_.colors.size()) colors->setArray(me_.colors.size());
  for (size_t i = 0; i < me_.colors.size(); ++i) colors->elements()[i]->setNumber(me_.colors[i]);
  // weapons: the weapon objects; weapon: the selected one.
  gs2::VarPtr list = pl->childOrCreate("weapons");
  auto objs = scripts_.weapon_objects();
  list->setArray(objs.size());
  for (size_t i = 0; i < objs.size(); ++i) list->elements()[i]->setObject(objs[i]);
  const World::Weapon* sel = weapons_.selected();
  gs2::VarPtr selv = sel ? scripts_.weapon(sel->name) : nullptr;
  if (selv) pl->childOrCreate("weapon")->setObject(selv);
  else pl->childOrCreate("weapon")->setNumber(0);
  // client.* and clientr.* are the script's own (kept between ticks).
  pl->childOrCreate("client")->setAcceptsAllProperties(true);
  pl->childOrCreate("clientr")->setAcceptsAllProperties(true);
  script_seen_.x = me_.x;
  script_seen_.y = me_.y;
  script_seen_.z = me_.z;
  script_seen_.dir = me_.dir;
  script_seen_.bombs = me_.bombs;
  script_seen_.arrows = me_.arrows;
  script_seen_.chat = me_.chat;
  script_seen_.ani = me_.gani;
  script_seen_.freeze = freeze_left_ > 0 ? freeze_left_ : -1;
}

void Program::sync_player_out() {
  // What a script set on `player` goes back to the player; the walk diff
  // and send_counts send it.
  gs2::VarPtr pl = scripts_.player();
  auto num = [&](const char* k) {
    gs2::VarPtr c = pl->child(k);
    return c ? c->number() : 0.0;
  };
  auto str = [&](const char* k) {
    gs2::VarPtr c = pl->child(k);
    return c ? c->string() : std::string();
  };
  if (num("x") != script_seen_.x) me_.x = num("x");
  if (num("y") != script_seen_.y) me_.y = num("y");
  if (static_cast<int>(num("z")) != script_seen_.z) me_.z = static_cast<int>(num("z"));
  if (static_cast<int>(num("dir")) != script_seen_.dir) me_.dir = static_cast<int>(num("dir")) & 3;
  if (static_cast<int>(num("bombs")) != script_seen_.bombs) me_.bombs = std::clamp(static_cast<int>(num("bombs")), 0, 99);
  if (static_cast<int>(num("darts")) != script_seen_.arrows) me_.arrows = std::clamp(static_cast<int>(num("darts")), 0, 99);
  if (str("ani") != script_seen_.ani) me_.gani = str("ani");
  if (num("freezetime") != script_seen_.freeze) freeze_left_ = std::max(0.0, num("freezetime"));
  // player.chat = text: the chat bubble and prop 12 (no onPlayerChats).
  if (str("chat") != script_seen_.chat) {
    me_.chat = str("chat");
    if (props_sent_) session_.connection().send(2, Net::gchar(World::kCurChat) + Net::gstring(me_.chat));
  }
  send_counts();
}

void Program::combat_effects() {
  // Bombs and blasts from bomb1.png, as the 2.x rebuilds draw them: a
  // 32 x 32 bomb per power (blue, white, red), flashing in its last 15
  // ticks; a blast's vertical and horizontal arms, fat to thin as it ages.
  // Shots are list 24 sprites on sprites.png.
  for (const auto& b : combat_.bombs()) {
    if (b.fuse < 15 && (b.fuse / 2) % 2 == 1) continue;
    world_.effects.push_back({{32 * ((b.power - 1) % 3), 0, 32, 32},
                              static_cast<int>(std::lround(b.x * Draw::kTile)),
                              static_cast<int>(std::lround(b.y * Draw::kTile)), "bomb1.png"});
  }
  for (const auto& b : combat_.blasts()) {
    int stage = std::min(3, b.age / 3);
    int cx = static_cast<int>(std::lround((b.x + 1) * Draw::kTile));
    int cy = static_cast<int>(std::lround((b.y + 1) * Draw::kTile));
    world_.effects.push_back({{32 * stage, 32, 32, 160}, cx - 16, cy - 80, "bomb1.png"});
    world_.effects.push_back({{0, 192 + 32 * stage, 128, 32}, cx - 64, cy - 16, "bomb1.png"});
  }
  for (const auto& sh : combat_.shots()) {
    Draw::Rect r = sprite_cell(sh.sprite);
    if (r.width > 0)
      world_.effects.push_back({r, static_cast<int>(std::lround(sh.x * Draw::kTile)),
                                static_cast<int>(std::lround(sh.y * Draw::kTile)), {}});
  }
}

// ----------------------------------------------------------- item list

std::vector<World::ItemCell> Program::item_cells() const {
  return World::layout_items(
      weapons_, canvas_.width(),
      [this](const std::string& name) -> std::pair<int, int> {
        const Draw::Image* img = assets_ ? assets_->image(name) : nullptr;
        return img ? std::pair<int, int>{img->width, img->height} : std::pair<int, int>{0, 0};
      },
      [](const std::string& text) { return Draw::ui_text_width(text, false); });
}

void Program::item_list_input(const Draw::InputEvent& e) {
  if (e.type != Draw::InputEvent::KeyDown) return;
  static const char* kArrows[4] = {"up", "left", "down", "right"};
  for (int d = 0; d < 4; ++d)
    if (e.key == kArrows[d]) {
      int to = World::move_in_items(item_cells(), weapons_.selected_index(), d);
      if (to >= 0) weapons_.select(to);
      return;
    }
  if (e.key == "delete") {
    const World::Weapon* w = weapons_.selected();
    if (!w || World::hidden_weapon(w->name)) return;
    std::string name = w->name;
    weapons_.remove(name);
    if (props_sent_) session_.connection().send(29, name);  // PLI_NPCWEAPONDEL
    weapons_.select(weapons_.selected_index());
    return;
  }
  if (e.key == "escape") item_list_open_ = false;
}

void Program::draw_item_list() {
  if (!item_list_open_) return;
  const int w = canvas_.width(), h = canvas_.height();
  Draw::Rect win{World::kItemWindowLeft, World::kItemWindowTop, w - World::kItemWindowMargin - World::kItemWindowLeft,
                 h - World::kItemWindowMargin - World::kItemWindowTop};
  // The window's own colours were not read; a dark panel with a light frame.
  canvas_.fill_rect(win, {0, 0, 64, 200});
  canvas_.frame_rect(win, {255, 255, 255, 255});
  const auto cells = item_cells();
  const int selected = weapons_.selected_index();
  const int scroll = World::item_scroll_offset(cells, selected, h);
  for (const auto& c : cells) {
    const int y = c.y - scroll;
    if (y < World::kItemCellsTop || y + c.h > h - World::kItemCellsBottom) continue;
    const World::Weapon& wp = weapons_.list()[static_cast<size_t>(c.index)];
    if (c.index == selected) canvas_.fill_rect({c.x, y, c.w, c.h}, {255, 212, 128, 255});
    const Draw::Image* img = wp.image.empty() ? nullptr : assets_->image(wp.image);
    int ix = c.x + (c.w - c.image_w) / 2, iy = y + 5;
    if (img)
      canvas_.blit(*img, ix, iy);
    else
      canvas_.frame_rect({ix, iy, c.image_w, c.image_h}, {160, 160, 160, 255});
    Draw::ui_draw_text(canvas_, c.x + (c.w - c.label_w) / 2, iy + c.image_h + 5, wp.name, {255, 255, 255, 255}, false);
  }
  passes_.push_back("ItemList");
}

}  // namespace Quattro::Shell
